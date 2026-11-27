// Headless --selftest: the editor's main functions on a real map.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/particles.h"
#include "game/sounds.h"
#include "project/bake.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/workspace.h"
#include "render/models.h"
#include "render/particles.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/terrain_sculpt.h"

struct SelfTestReport {
    std::string text;
    bool ok = true;
};

static void check(SelfTestReport& report, bool passed, const std::string& what) {
    report.text += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    report.ok &= passed;
}

static void test_binconfig(const Editor& editor, const std::string& project, const fs::path& out,
                           SelfTestReport& report) {
    std::vector<uint8_t> projectBytes;
    if (report.ok && editor.vfs.read("projects/" + project + "/client_project", projectBytes, false)) {
        bc::Node root = bc::load(projectBytes);
        auto out1 = bc::dump(root);
        auto out2 = bc::dump(bc::load(out1));
        report.ok &= out1 == out2;
        report.text +=
            "binconfig stable: " + std::to_string(out1 == out2) + " size " + std::to_string(out1.size()) + "\n";
        FILE* file = _wfopen((out.wstring() + L".dump").c_str(), L"wb");
        if (file) {
            fwrite(out1.data(), 1, out1.size(), file);
            fclose(file);
        }
    } else {
        report.ok = false;
        report.text += "cannot read project\n";
    }
}

static void test_euler(const Editor& editor, SelfTestReport& report) {
    float worst = 0;
    srand(7);
    for (int trial = 0; trial < 2000; trial++) {
        float angles[3] = {(rand() / (float)RAND_MAX * 2 - 1) * 3.14f, (rand() / (float)RAND_MAX * 2 - 1) * 1.5f,
                           (rand() / (float)RAND_MAX * 2 - 1) * 3.14f},
              recovered[3];
        XMMATRIX original = rotation_of(angles);
        euler_of(original, recovered);
        XMMATRIX roundTrip = rotation_of(recovered);
        for (int row = 0; row < 4; row++)
            worst = std::max(worst, XMVectorGetX(XMVector4LengthEst(original.r[row] - roundTrip.r[row])));
    }
    report.ok &= worst < 1e-4f;
    report.text += "euler worst " + std::to_string(worst) + "\nfiles " + std::to_string(editor.vfs.files.size()) + "\n";
}

static void test_bake_folder(const Editor& editor, const fs::path& out, SelfTestReport& report) {
    std::string gameText = editor.settings.game069.u8string(),
                parentText = editor.settings.game069.parent_path().u8string();
    check(report,
          !test_copy_problem(gameText, gameText).empty() && !test_copy_problem(gameText, parentText).empty() &&
              !test_copy_problem(gameText, (editor.settings.game069 / "binaries").u8string()).empty() &&
              test_copy_problem(gameText, (out.parent_path() / "a new test copy").u8string()).empty() &&
              !test_copy_marked((out.parent_path() / "a new test copy").u8string()),
          "Bake refuses the game folder as test copy and accepts a new folder");
}

static void test_ground(Editor& editor, Renderer& renderer, const std::string& project, SelfTestReport& report) {
    terr_collect(editor, true);
    if (editor.terrain.pieces.empty())
        return;
    TerrPiece& piece = editor.terrain.pieces[0];
    const TerrFile* renderFile = nullptr;
    for (auto& file : piece.files)
        if (file.render && file.path.find("/render/lod") == std::string::npos) {
            renderFile = &file;
            break;
        }
    XMFLOAT3 centre{0, 0, 0};
    if (renderFile)
        XMStoreFloat3(
            &centre,
            XMVector3TransformCoord(
                XMLoadFloat3((const XMFLOAT3*)&editor.vfs
                                 .mem[renderFile->path][renderFile->vertexOffset +
                                                        (size_t)(renderFile->vertexCount / 2) * renderFile->stride]),
                XMLoadFloat4x4(&piece.world)));
    std::string was = piece.model;
    float before = ground_below(editor, centre.x, centre.z, centre.y + 80).point.y;
    editor.terrain.radius = 5;
    editor.terrain.strength = 2;
    terr_begin_stroke(editor, G_RAISE);
    int moved = terr_apply(editor, renderer, centre, 0.5f, G_RAISE);
    terr_end_stroke(editor);
    float after = ground_below(editor, centre.x, centre.z, centre.y + 80).point.y;
    bool collisionMoved = false, ownCopy = false;
    for (auto& path : editor.terrain.dirty) {
        if (path.find("collision/vertices") != std::string::npos)
            collisionMoved = true;
        if (path.find(terr_tag(editor.project) + ".model/") != std::string::npos)
            ownCopy = true;
    }
    check(report, moved > 0 && after > before + 0.5f && collisionMoved && ownCopy,
          "ground raise: " + std::to_string(moved) + " vertices, height " + std::to_string(before) + " -> " +
              std::to_string(after) + ", collision moved, map-own copy of " + was);
    undo(editor, renderer);
    float back = ground_below(editor, centre.x, centre.z, centre.y + 80).point.y;
    check(report, fabsf(back - before) < 0.01f, "ground undo restores the height");
    editor.terrain.dirty.clear();
    editor.vfs.mem.clear();
    editor.terrain.pieces.clear();
    for (auto& modelName : std::vector<std::string>{was, was + terr_tag(editor.project)})
        drop_model(renderer, modelName);
    check(report, open_project(editor, renderer, project), "project reopened after the ground test");
}

static void test_sounds(Editor& editor, Renderer& renderer, SelfTestReport& report) {
    int emitter = -1;  // the first emitter that names a sound (some are left empty)
    if (bc::Node* clients = list_node(editor.project, L_CLIENT))
        for (int index = 0; index < (int)clients->kids.size() && emitter < 0; index++)
            if (gets(&clients->kids[index], "game_object_type") == "object_sound" &&
                !gets(&clients->kids[index], "sound_name").empty())
                emitter = index;
    if (emitter < 0)
        return;
    std::string soundName = gets(obj(editor.project, L_CLIENT, emitter), "sound_name"),
                ogg = snd_ogg(editor.vfs, soundName);
    std::vector<uint8_t> oggBytes;
    int channels = 0, rate = 0, samples = 0;
    short* pcm = nullptr;
    if (!ogg.empty() && editor.vfs.read(ogg, oggBytes)) {
        samples = stb_vorbis_decode_memory(oggBytes.data(), (int)oggBytes.size(), &channels, &rate, &pcm);
        free(pcm);
    }
    snd_library(editor.vfs, editor.sounds);
    check(report,
          (!kSndCanPlay || (samples > 0 && rate > 0)) && !ogg.empty() && snd_id(editor.vfs, soundName) != 0 &&
              !editor.sounds.library.empty(),
          "sound " + soundName + ": " + std::to_string(samples) + " samples at " + std::to_string(rate) +
              " Hz, range " + std::to_string((int)snd_range(editor.vfs, editor.sounds, soundName)) + " m, library " +
              std::to_string(editor.sounds.library.size()));
    size_t before = list_node(editor.project, L_CLIENT)->kids.size();
    int copy = clone_object(editor, renderer, L_CLIENT, emitter, {1, 2, 3});
    check(report,
          copy >= 0 && list_node(editor.project, L_CLIENT)->kids.size() == before + 1 &&
              gets(obj(editor.project, L_CLIENT, copy), "guid_path") !=
                  gets(obj(editor.project, L_CLIENT, emitter), "guid_path") &&
              gets(obj(editor.project, L_CLIENT, copy), "name") != gets(obj(editor.project, L_CLIENT, emitter), "name"),
          "add emitter: a copy with its own guid and name");
    undo(editor, renderer);
    editor.sel = {};
}

static void test_anomalies(Editor& editor, Renderer& renderer, SelfTestReport& report) {
    anom_scan(editor.project, editor.anomalies);
    int cores = 0, linked = 0, kinds = 0;
    if (bc::Node* clients = list_node(editor.project, L_CLIENT))
        for (auto& object : clients->kids)
            cores += gets(&object, "game_object_type") == "timeout_anomaly_core";
    for (auto& spot : editor.anomalies.spots)
        for (auto& kind : spot.kinds) {
            kinds++;
            linked += kind.zone.index >= 0 && kind.container >= 0;
        }
    check(report, kinds == cores && linked == kinds,
          "anomalies: " + std::to_string(editor.anomalies.spots.size()) + " spots, " + std::to_string(kinds) +
              " cores, all linked to a zone and a container");
    if (!cores)
        return;
    const FxEffect* effect = fx_effect(
        editor.vfs, renderer,
        gets(obj(editor.project, L_CLIENT, editor.anomalies.spots[0].kinds[0].core), "damage_anomaly_particle"));
    FxRun run;
    fx_start(run, &effect->fx, 1);
    for (int step = 0; step < 90; step++)
        fx_step(run, 1 / 30.f);
    int drawn = 0;
    for (size_t emitter = 0; emitter < effect->fx.emitters.size(); emitter++)
        drawn += fx_drawn(*effect, emitter);
    int particles = fx_count(run);
    check(report, effect->fx.found && drawn > 0 && particles > 0,
          "anomaly effect: " + std::to_string(drawn) + " emitters play, " + std::to_string(particles) +
              " particles after 3 s");
}

struct EditedMesh {
    int src = -1, dup = -1;
    std::vector<int> pairs, dupPairs;
};

static EditedMesh test_editing(Editor& editor, Renderer& renderer, SelfTestReport& report) {
    EditedMesh mesh;
    size_t visualCount = list_node(editor.project, L_VISUAL)->kids.size(),
           collisionCount = list_node(editor.project, L_COLLISION)->kids.size();
    for (int index = 0; index < (int)visualCount && mesh.src < 0; index++) {
        mesh.pairs = paired_collision(editor, index);
        if (!mesh.pairs.empty())
            mesh.src = index;
    }
    check(report, mesh.src >= 0,
          "a mesh with paired collision: #" + std::to_string(mesh.src) + " " +
              gets(obj(editor.project, L_VISUAL, mesh.src), "model_name") + " pairs " +
              std::to_string(mesh.pairs.size()));
    editor.sel = {L_VISUAL, mesh.src};
    duplicate_sel(editor, renderer);
    check(report,
          list_node(editor.project, L_VISUAL)->kids.size() == visualCount + 1 &&
              list_node(editor.project, L_COLLISION)->kids.size() == collisionCount + mesh.pairs.size(),
          "duplicate copies the mesh and its collision");
    mesh.dup = editor.sel.index;
    float position[3], rotation[3] = {0, 0.5f, 0}, scale[3] = {1, 1, 1};
    getv(obj(editor.project, L_VISUAL, mesh.dup), "position", position);
    position[0] += 5;
    mesh.dupPairs = paired_collision(editor, mesh.dup);
    set_transform(editor.project, editor.vfs, renderer, editor.sel, position, rotation, scale, mesh.dupPairs);
    check(report,
          mesh.dupPairs.size() == mesh.pairs.size() && paired_collision(editor, mesh.dup).size() == mesh.pairs.size(),
          "moved + rotated mesh keeps its collision paired");
    Hit hit = pick(editor, XMVectorSet(position[0], position[1] + 200, position[2], 1), XMVectorSet(0, -1, 0, 0));
    check(report, hit.inst >= 0,
          "pick straight down hits " + (hit.inst >= 0 ? editor.project.inst[hit.inst].label : std::string("nothing")));
    drop_to_ground(editor, renderer);
    float dropped[3];
    getv(obj(editor.project, L_VISUAL, mesh.dup), "position", dropped);
    check(report, fabsf(dropped[1] - position[1]) < 50,
          "drop to ground: y " + std::to_string(position[1]) + " -> " + std::to_string(dropped[1]));
    float at[3] = {position[0] + 3, position[1], position[2]};
    int placed = place_model(editor, renderer, "props/cover/plywood_01", at, true);
    check(report,
          placed >= 0 && list_node(editor.project, L_COLLISION)->kids.size() > collisionCount + mesh.pairs.size(),
          "place plywood_01 with collision: " + editor.log.status);
    check(report, collision_changed(editor.project), "collision change detected");
    size_t visualsBeforeDelete = list_node(editor.project, L_VISUAL)->kids.size();
    editor.sel = {L_VISUAL, placed};
    delete_sel(editor, renderer);
    check(report, list_node(editor.project, L_VISUAL)->kids.size() == visualsBeforeDelete - 1, "delete");
    undo(editor, renderer);
    check(report, list_node(editor.project, L_VISUAL)->kids.size() == visualsBeforeDelete, "undo");
    redo(editor, renderer);
    check(report, list_node(editor.project, L_VISUAL)->kids.size() == visualsBeforeDelete - 1, "redo");
    return mesh;
}

// The map is put back as it was afterwards: the later checks expect it.
static void test_group_tools(Editor& editor, Renderer& renderer, const EditedMesh& mesh, SelfTestReport& report) {
    bc::Node before = editor.project.root;
    int src = mesh.src, dup = mesh.dup;
    editor.tools.snapGrid = true;
    editor.tools.gridStep = 1;
    editor.tools.snapAngle = true;
    editor.tools.angleStep = 15;
    std::vector<Sel> two{{L_VISUAL, src}, {L_VISUAL, dup}};
    select_set(editor, two);
    check(report, editor.selSet.size() == 2 && is_selected(editor, L_VISUAL, src) && is_selected(editor, L_VISUAL, dup),
          "select two");
    float a0[3], b0[3];
    getv(obj(editor.project, L_VISUAL, src), "position", a0);
    getv(obj(editor.project, L_VISUAL, dup), "position", b0);
    check(report, hold_selection(editor) && editor.tools.held.size() == 2, "hold the group");
    apply_held(editor, renderer, {3, 0, 0}, XMMatrixIdentity(), 1, -1);
    float a1[3], b1[3];
    getv(obj(editor.project, L_VISUAL, src), "position", a1);
    getv(obj(editor.project, L_VISUAL, dup), "position", b1);
    check(report,
          fabsf(a1[0] - a0[0] - 3) < 1e-3f && fabsf(b1[0] - b0[0] - 3) < 1e-3f &&
              paired_collision(editor, src).size() == mesh.pairs.size(),
          "group move keeps offsets and collision");
    hold_selection(editor);
    apply_held(editor, renderer, {0, 0, 0}, XMMatrixRotationY(XM_PIDIV2), 1, -1);
    float a2[3], b2[3];
    getv(obj(editor.project, L_VISUAL, src), "position", a2);
    getv(obj(editor.project, L_VISUAL, dup), "position", b2);
    float d1 = hypotf(a1[0] - b1[0], a1[2] - b1[2]), d2 = hypotf(a2[0] - b2[0], a2[2] - b2[2]);
    check(report, fabsf(d1 - d2) < 1e-2f && paired_collision(editor, dup).size() == mesh.dupPairs.size(),
          "group rotate about the pivot keeps distances");
    check(report, snap_to_step(2.6f, 1) == 3 && snap_to_step(-0.26f, 0.5f) == -0.5f, "snap rounding");
    size_t groupVisualCount = list_node(editor.project, L_VISUAL)->kids.size(),
           groupCollisionCount = list_node(editor.project, L_COLLISION)->kids.size();
    copy_sel(editor);
    paste_at(editor, renderer, {a2[0] + 20, a2[1], a2[2]});
    check(report,
          list_node(editor.project, L_VISUAL)->kids.size() == groupVisualCount + 2 &&
              list_node(editor.project, L_COLLISION)->kids.size() ==
                  groupCollisionCount + mesh.pairs.size() + mesh.dupPairs.size() &&
              editor.selSet.size() == 2,
          "copy / paste two meshes with collision");
    delete_sel(editor, renderer);
    check(report,
          list_node(editor.project, L_VISUAL)->kids.size() == groupVisualCount &&
              list_node(editor.project, L_COLLISION)->kids.size() == groupCollisionCount,
          "group delete removes the meshes and their collision");
    Model* plywood = model(editor.vfs, renderer, "props/cover/plywood_01");
    float standPosition[3], standRotation[3];
    stand_on(*plywood, {a2[0], a2[1], a2[2]}, {0, 1, 0}, XM_PIDIV2, 2, false, standPosition, standRotation);
    check(report,
          fabsf(standPosition[1] - (a2[1] - plywood->bmin.y * 2)) < 1e-3f &&
              fabsf(standRotation[1] - XM_PIDIV2) < 1e-3f,
          "stand on a surface: lowest point on it, yaw kept");
    editor.tools.brushModels = {"props/cover/plywood_01"};
    editor.tools.brushCount = 4;
    editor.tools.brushSpacing = 1.5f;
    editor.tools.brushRadius = 8;
    editor.tools.brushErase = false;
    size_t visualsBeforeBrush = list_node(editor.project, L_VISUAL)->kids.size();
    dab(editor, renderer, {a2[0], a2[1], a2[2]});
    size_t visualsAfterBrush = list_node(editor.project, L_VISUAL)->kids.size();
    editor.tools.brushErase = true;
    dab(editor, renderer, {a2[0], a2[1], a2[2]});
    check(report,
          visualsAfterBrush > visualsBeforeBrush &&
              list_node(editor.project, L_VISUAL)->kids.size() == visualsBeforeBrush,
          "brush places " + std::to_string(visualsAfterBrush - visualsBeforeBrush) + " and erases them");
    editor.tools.brushModels.clear();
    editor.tools.brushErase = false;
    select_only(editor, {});
    editor.project.root = before;
    rebuild(editor, renderer);
}

static void test_save_reload(Editor& editor, Renderer& renderer, const std::string& project, int dup,
                             SelfTestReport& report) {
    size_t savedVisualCount = list_node(editor.project, L_VISUAL)->kids.size(),
           savedCollisionCount = list_node(editor.project, L_COLLISION)->kids.size();
    check(report,
          save_project(editor) &&
              fs::exists(editor.settings.overlay / "projects" / fs::u8path(project) / "client_project"),
          "save: " + editor.log.status);
    check(report,
          open_project(editor, renderer, project) &&
              list_node(editor.project, L_VISUAL)->kids.size() == savedVisualCount &&
              list_node(editor.project, L_COLLISION)->kids.size() == savedCollisionCount,
          "reload from overlay: " + editor.log.status);
    float r2[3];
    getv(obj(editor.project, L_VISUAL, dup), "rotation", r2);
    check(report, fabsf(r2[1] - 0.5f) < 1e-5f, "rotation saved");
}

static void test_game_folders(Editor& editor, Renderer& renderer, UiState& ui, const fs::path& out,
                              SelfTestReport& report) {
    editor.settings.settingsFile = out.parent_path() / "settings_test.ini";
    editor.settings.settingsDir = out.parent_path();
    editor.settings.workspaces = {
        {"A = 0.69 (spaces, =)", editor.settings.game069.u8string(), editor.settings.game047.u8string(), "",
         (out.parent_path() / "wsA").u8string(), "--env x=1 --env y=2", ""},
        {"B 0.47", editor.settings.game047.u8string(), "", "", (out.parent_path() / "wsB").u8string(), "", ""}};
    editor.settings.python = "py -3";
    editor.settings.autoOpenLast = true;
    save_settings(editor.settings);
    auto before = editor.settings.workspaces;
    editor.settings.workspaces.clear();
    editor.settings.python.clear();
    check(report,
          load_settings(editor.settings) && editor.settings.workspaces.size() == 2 &&
              editor.settings.workspaces[0].name == before[0].name &&
              editor.settings.workspaces[0].bakeArgs == before[0].bakeArgs &&
              editor.settings.workspaces[1].game == before[1].game && editor.settings.python == "py -3" &&
              editor.settings.autoOpenLast,
          "settings saved and read back");
    bool okA = open_workspace(editor, renderer, ui, 0) && list_node(editor.project, L_VISUAL) == nullptr &&
               std::count(editor.projects.begin(), editor.projects.end(), "level_01/day_tdm") == 1;
    check(report, okA, "open game folder A: " + editor.log.status);
    bool okA2 = open_project(editor, renderer, "level_01/day_tdm") && renderer.models.size() > 50;
    check(report, okA2, "a map of A loads its models (" + std::to_string(renderer.models.size()) + ")");
    if (!editor.settings.game047.empty()) {
        bool okB = open_workspace(editor, renderer, ui, 1) && renderer.models.empty();
        okB = okB && open_project(editor, renderer, "level_01/day_tdm") && renderer.models.size() > 50;
        check(report, okB, "switch to B (0.47), models " + std::to_string(renderer.models.size()));
        check(report, editor.settings.overlay == out.parent_path() / "wsB" / "overlay", "B edits go to its own folder");
    } else
        report.text += "no 0.47 folder: the switch to B is skipped\n";
    editor.settings.workspaces.push_back(Workspace{"bad", out.parent_path().u8string()});
    bool refused = !open_workspace(editor, renderer, ui, 2) && !editor.settings.wsError.empty();
    check(report, refused, "a folder without archives is refused: " + editor.settings.wsError);
}

int cli_selftest(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    const std::string& project = args.project;
    const fs::path& out = args.out;
    SelfTestReport report;
    report.ok = args.vfsOk;
    test_binconfig(editor, project, out, report);
    test_euler(editor, report);
    D3D_FEATURE_LEVEL featureLevel;
    if (report.ok && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                 D3D11_SDK_VERSION, &renderer.dev, &featureLevel, &renderer.ctx))) {
        editor.settings.overlay = out.parent_path() / "overlay_test";
        editor.vfs.overlay = editor.settings.overlay;
        std::error_code ec;
        fs::remove_all(editor.settings.overlay, ec);
        check(report, open_project(editor, renderer, project), "open " + project);
        check(report, tools_ok(editor.settings.root),
              "Vostok Editor " VOSTOK_VERSION ": helper tools found in " + editor.settings.root.u8string());
        test_bake_folder(editor, out, report);
        test_ground(editor, renderer, project, report);
        test_sounds(editor, renderer, report);
        test_anomalies(editor, renderer, report);
        EditedMesh mesh = test_editing(editor, renderer, report);
        test_group_tools(editor, renderer, mesh, report);
        test_save_reload(editor, renderer, project, mesh.dup, report);
        test_game_folders(editor, renderer, ui, out, report);
    } else
        report.text += "no D3D device for the edit test\n";
    report.text += report.ok ? "OK\n" : "FAIL\n";
    FILE* file = _wfopen(out.c_str(), L"wb");
    if (file) {
        fwrite(report.text.data(), 1, report.text.size(), file);
        fclose(file);
    }
    return report.ok ? 0 : 1;
}
