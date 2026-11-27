// Headless mode --command-test: every kind of edit command on a real map, undone and redone byte for byte.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/sounds.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/renderer.h"
#include "tools/asset_import.h"
#include "tools/edit_tools.h"
#include "tools/terrain_sculpt.h"

// The tree as Save writes it (key frames synced), then the in-memory files of the models it uses, in path order.
std::vector<uint8_t> project_bytes(Editor& editor) {
    bc::Node tree = editor.project.root;
    bc::sync_env_keyframes(tree);
    std::vector<uint8_t> bytes = bc::dump(tree);
    std::set<std::string> models;
    for (int list : {L_VISUAL, L_COLLISION})
        if (bc::Node* objects = list_node(editor.project, list))
            for (auto& object : objects->kids)
                models.insert(base_model(gets(&object, "model_name")));
    std::map<std::string, const std::vector<uint8_t>*> files;
    for (auto& [path, fileBytes] : editor.vfs.mem) {
        size_t modelEnd = path.find(".model/");
        if (path.rfind("models/", 0) == 0 && modelEnd != std::string::npos &&
            models.count(path.substr(7, modelEnd - 7)))
            files[path] = &fileBytes;
    }
    for (auto& [path, fileBytes] : files) {
        bytes.insert(bytes.end(), path.begin(), path.end());
        bytes.insert(bytes.end(), fileBytes->begin(), fileBytes->end());
    }
    return bytes;
}

// The middle vertex of the first ground piece's full-detail render surface.
bool ground_point(Editor& editor, XMFLOAT3& out) {
    terr_collect(editor, true);
    for (auto& piece : editor.terrain.pieces)
        for (auto& file : piece.files)
            if (file.render && file.path.find("/render/lod") == std::string::npos) {
                const uint8_t* vertex =
                    &editor.vfs.mem[file.path][file.vertexOffset + (size_t)(file.vertexCount / 2) * file.stride];
                XMStoreFloat3(
                    &out, XMVector3TransformCoord(XMLoadFloat3((const XMFLOAT3*)vertex), XMLoadFloat4x4(&piece.world)));
                return true;
            }
    return false;
}

void ground_stroke(Editor& editor, Renderer& renderer, XMFLOAT3 at, int tool) {
    editor.terrain.radius = 5;
    editor.terrain.strength = 2;
    terr_begin_stroke(editor, tool);
    terr_apply(editor, renderer, at, 0.5f, tool);
    terr_end_stroke(editor);
}

// states[k]: the project's bytes after the first k commands.
struct CommandTest {
    Editor& editor;
    Renderer& renderer;
    std::string report;
    bool ok = true;
    std::vector<std::vector<uint8_t>> states;
};

static void check(CommandTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}

static void run_command(CommandTest& test, const std::string& kind, const std::function<void()>& apply) {
    Editor& editor = test.editor;
    History& history = editor.project.history;
    int doneBefore = history.done;
    std::vector<uint8_t> before = project_bytes(editor);
    apply();
    std::vector<uint8_t> after = project_bytes(editor);
    bool one = history.done == doneBefore + 1 && history.done == (int)history.commands.size();
    std::string name = one ? history.commands.back().name : "?";
    undo(editor, test.renderer);
    bool undone = project_bytes(editor) == before;
    redo(editor, test.renderer);
    bool redone = project_bytes(editor) == after;
    check(test, one && after != before && undone && redone,
          kind + ": \"" + name + "\"" + (one ? "" : " NOT ONE COMMAND") + (after != before ? "" : " CHANGES NOTHING") +
              (undone ? ", undo gives the bytes before" : ", UNDO DIFFERS") +
              (redone ? ", redo the bytes after" : ", REDO DIFFERS"));
    test.states.push_back(after);
}

static void run_every_command(CommandTest& test, XMFLOAT3 ground) {
    Editor& editor = test.editor;
    Renderer& renderer = test.renderer;
    int mesh = -1;
    if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int index = 0; index < (int)visuals->kids.size() && mesh < 0; index++)
            if (!paired_collision(editor, index).empty())
                mesh = index;
    check(test, mesh >= 0, "a mesh with paired collision");
    float spot[3] = {0, 0, 0};
    getv(obj(editor.project, L_VISUAL, mesh), "position", spot);
    const std::string plywood = "props/cover/plywood_01";
    int placed = -1, copy = -1;

    run_command(test, "place", [&] {
        float at[3] = {spot[0] + 3, spot[1], spot[2]};
        placed = place_model(editor, renderer, plywood, at, true);
    });
    run_command(test, "property", [&] { set_property(editor, renderer, L_VISUAL, placed, "scale", "2,2,2"); });
    run_command(test, "environment", [&] { set_property(editor, renderer, -1, 0, "fog_density", "0.031"); });
    run_command(test, "duplicate", [&] {
        select_only(editor, {L_VISUAL, mesh});
        duplicate_sel(editor, renderer);
        copy = editor.sel.index;
    });
    run_command(test, "move, turn and scale", [&] {
        select_only(editor, {L_VISUAL, copy});
        transform_sel(editor, renderer, {2, 0, 1}, 0.7f, 1.25f);
    });
    run_command(test, "drop to ground", [&] {
        select_only(editor, {L_VISUAL, copy});
        drop_to_ground(editor, renderer);
    });
    std::vector<Sel> pasted;
    run_command(test, "paste", [&] {
        select_set(editor, {{L_VISUAL, mesh}, {L_VISUAL, copy}});
        copy_sel(editor);
        paste_at(editor, renderer, {spot[0] + 20, spot[1], spot[2]});
        pasted = editor.selSet;
    });
    run_command(test, "delete", [&] {
        select_set(editor, pasted);
        delete_sel(editor, renderer);
    });
    editor.tools.brushModels = {plywood};
    editor.tools.brushCount = 4;
    editor.tools.brushSpacing = 1.5f;
    editor.tools.brushRadius = 8;
    run_command(test, "brush paint", [&] {
        editor.tools.brushErase = false;
        brush_begin(editor, renderer, {spot[0], spot[1], spot[2] + 15});
        dab(editor, renderer, {spot[0] + 6, spot[1], spot[2] + 15});
        editor.tools.stroke = false;
    });
    run_command(test, "brush erase", [&] {
        editor.tools.brushErase = true;
        brush_begin(editor, renderer, {spot[0], spot[1], spot[2] + 15});
        editor.tools.stroke = false;
        editor.tools.brushErase = false;
    });
    run_command(test, "sky",
                [&] { sky_apply(editor.project, editor.log, "command_test_sky", false, 0.8f, 0.3f, true, true); });
    int emitter = first_of_type(editor.project, "object_sound");
    std::string sound = emitter >= 0 ? gets(obj(editor.project, L_CLIENT, emitter), "sound_name") : "";
    check(test, !sound.empty(), "a sound emitter to copy");
    run_command(test, "sound emitter (a command of two)", [&] { sound_place(editor, renderer, sound, false); });
    run_command(test, "ground raise (makes the map's own copy)",
                [&] { ground_stroke(editor, renderer, ground, G_RAISE); });
    run_command(test, "ground lower (on the own copy)", [&] { ground_stroke(editor, renderer, ground, G_LOWER); });
}

static void test_history(CommandTest& test) {
    Editor& editor = test.editor;
    Renderer& renderer = test.renderer;
    History& history = editor.project.history;
    const std::vector<std::vector<uint8_t>>& states = test.states;
    int count = (int)states.size() - 1;
    undo_to(editor, renderer, 0);
    check(test, history.done == 0 && project_bytes(editor) == states[0],
          "all " + std::to_string(count) + " commands undone: the project as opened, byte for byte");
    undo_to(editor, renderer, count / 2);
    check(test, project_bytes(editor) == states[count / 2],
          "jump to after command " + std::to_string(count / 2) + ": its bytes");
    undo_to(editor, renderer, count);
    check(test, project_bytes(editor) == states[count], "all redone: the bytes after the last command");

    begin_command(editor.project, "Nothing");
    undo(editor, renderer);
    check(test,
          history.done == count - 1 && (int)history.commands.size() == count &&
              project_bytes(editor) == states[count - 1],
          "a command that changed nothing is dropped");
    redo(editor, renderer);

    for (int step = 0; step < 45; step++)
        set_property(editor, renderer, -1, 0, "fog_density", std::to_string(0.001 * (step + 1)));
    check(test, history.commands.size() == 40 && history.done == 40,
          "the history keeps the last " + std::to_string(history.commands.size()) + " commands");
}

static XMFLOAT3 bounds_middle(Editor& editor, Sel object) {
    const Inst* instance = inst_of(editor.project, object.list, object.index);
    return {(instance->wmin.x + instance->wmax.x) / 2, (instance->wmin.y + instance->wmax.y) / 2,
            (instance->wmin.z + instance->wmax.z) / 2};
}
static float distance(XMFLOAT3 first, XMFLOAT3 second) {
    return XMVectorGetX(XMVector3Length(XMLoadFloat3(&first) - XMLoadFloat3(&second)));
}

struct PivotTurn {
    float middleMoved = 0, positionMoved = 0;
    bool pairFollows = false, undone = false;
};
static PivotTurn turn_once(CommandTest& test, Sel object, FXMMATRIX turn, bool atOrigin) {
    Editor& editor = test.editor;
    std::vector<uint8_t> before = project_bytes(editor);
    XMFLOAT3 middle = bounds_middle(editor, object);
    float start[3], position[3], pairPosition[3] = {0, 0, 0};
    getv(obj(editor.project, object.list, object.index), "position", start);
    editor.settings.pivotAtOrigin = atOrigin;
    hold_selection(editor);
    begin_command(editor.project, "Rotate");
    apply_held(editor, test.renderer, {0, 0, 0}, turn, 1, -1);
    PivotTurn result;
    result.middleMoved = distance(bounds_middle(editor, object), middle);
    getv(obj(editor.project, object.list, object.index), "position", position);
    result.positionMoved = distance({start[0], start[1], start[2]}, {position[0], position[1], position[2]});
    std::vector<int> pairs = paired_collision(editor, object.index);
    if (!pairs.empty())
        getv(obj(editor.project, L_COLLISION, pairs[0]), "position", pairPosition);
    result.pairFollows = !pairs.empty() && distance({position[0], position[1], position[2]},
                                                    {pairPosition[0], pairPosition[1], pairPosition[2]}) < 1e-5f;
    undo(editor, test.renderer);
    result.undone = project_bytes(editor) == before;
    editor.settings.pivotAtOrigin = false;
    return result;
}

// The Kamaz model's origin is on the ground, off its middle, so the centre and origin pivots differ.
static void test_pivot(CommandTest& test) {
    Editor& editor = test.editor;
    int truck = -1;
    if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int index = 0; index < (int)visuals->kids.size() && truck < 0; index++)
            if (gets(&visuals->kids[index], "model_name") == "vehicle/truck/kamaz_tentopen")
                truck = index;
    check(test, truck >= 0 && inst_of(editor.project, L_VISUAL, truck)->model, "the Kamaz truck with its model");
    if (truck < 0)
        return;
    Sel object{L_VISUAL, truck};
    select_only(editor, object);
    bool centreOk = true;
    bool originOk = true;
    float originMoved[2] = {0, 0};
    XMMATRIX turns[2] = {XMMatrixRotationY(XM_PIDIV2), XMMatrixRotationX(XM_PIDIV2)};
    for (int axis = 0; axis < 2; axis++) {
        PivotTurn centre = turn_once(test, object, turns[axis], false);
        centreOk &= centre.middleMoved < 0.01f && centre.pairFollows && centre.undone;
        PivotTurn origin = turn_once(test, object, turns[axis], true);
        originOk &= origin.positionMoved < 1e-5f && origin.undone;
        originMoved[axis] = origin.middleMoved;
    }
    check(test, centreOk,
          "Kamaz turned 90 deg about y and about x with the pivot at its centre: the bounds' middle stays (within "
          "1 cm), the collision copies follow, undo gives the bytes before");
    char text[96];
    snprintf(text, sizeof text, "the same turns about the origin keep the position and move the middle %.1f / %.1f m",
             originMoved[0], originMoved[1]);
    check(test, originOk && originMoved[1] > 0.5f, text);
}

static bool copy_in_memory(const Editor& editor) {
    std::string tag = terr_tag(editor.project) + ".model/";
    for (auto& [path, fileBytes] : editor.vfs.mem)
        if (path.find(tag) != std::string::npos)
            return true;
    return false;
}

static bool copy_in_overlay(const Editor& editor, const std::string& file = "") {
    std::string tag = terr_tag(editor.project) + ".model/" + file;
    std::error_code ec;
    for (auto& entry : fs::recursive_directory_iterator(editor.settings.overlay, ec)) {
        std::string path = entry.path().generic_u8string();
        if (file.empty() ? path.find(tag) != std::string::npos : ends_with(path, tag.c_str()))
            return true;
    }
    return false;
}

static void test_undone_copy(CommandTest& test, const std::string& project, const fs::path& out) {
    Editor& editor = test.editor;
    Renderer& renderer = test.renderer;
    fs::path overlay = out.parent_path() / "overlay_commands";
    std::error_code ec;
    fs::remove_all(overlay, ec);
    editor.settings.overlay = overlay;
    editor.vfs.overlay = overlay;
    // The map as shipped again; the copy files made above stay in memory, as in the editor.
    check(test, open_project(editor, renderer, project), "reopen " + project + " with an empty overlay");
    XMFLOAT3 ground{};
    ground_point(editor, ground);
    ground_stroke(editor, renderer, ground, G_RAISE);
    undo(editor, renderer);
    bool saved = save_project(editor);
    check(test, saved && !copy_in_overlay(editor) && copy_in_memory(editor),
          "ground stroke undone, saved: no copy written, its files wait in memory for a redo");
    set_property(editor, renderer, -1, 0, "fog_density", "0.017");
    saved = save_project(editor);
    check(test, saved && !copy_in_overlay(editor) && !copy_in_memory(editor),
          "a new command (no redo left), saved: no copy written, its files forgotten");
    ground_point(editor, ground);
    ground_stroke(editor, renderer, ground, G_RAISE);
    undo(editor, renderer);
    save_project(editor);
    redo(editor, renderer);
    saved = save_project(editor);
    check(test, saved && copy_in_overlay(editor, "settings"),
          "a stroke undone, saved, redone, saved: its copy is written, settings included");
    fs::remove_all(overlay, ec);
}

int cli_command_test(Editor& editor, Renderer& renderer, UiState&, const CliArgs& args) {
    CommandTest test{editor, renderer};
    test.ok = args.vfsOk;
    D3D_FEATURE_LEVEL featureLevel;
    if (test.ok && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &renderer.dev, &featureLevel, &renderer.ctx))) {
        check(test, open_project(editor, renderer, args.project), "open " + args.project);
        // The ground files are loaded into memory first, so the first state holds them as every later one does.
        XMFLOAT3 ground{};
        check(test, ground_point(editor, ground), "a ground piece to sculpt");
        test.states.push_back(project_bytes(editor));
        run_every_command(test, ground);
        test_history(test);
        test_pivot(test);
        test_undone_copy(test, args.project, args.out);
    } else
        test.report += "no D3D device for the command test\n";
    test.report += test.ok ? "OK\n" : "FAIL\n";
    FILE* file = _wfopen(args.out.c_str(), L"wb");
    if (file) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
