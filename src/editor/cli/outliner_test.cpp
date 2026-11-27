// Headless --outliner-test and --outliner-bench: the Outliner on a real map, offscreen.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "project/bookmarks.h"
#include "project/editor_data.h"
#include "project/editor_groups.h"
#include "project/editor_layers.h"
#include "project/multi_edit.h"
#include "project/project.h"
#include "project/visibility.h"
#include "render/models.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"
#include "ui/ui.h"

static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static const std::string kGroup = "test group";
static const std::string kLayer = "test layer";

struct OutlinerTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
};

static void check(OutlinerTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static XMFLOAT3 centre_of(const Inst& inst) {
    return {(inst.wmin.x + inst.wmax.x) / 2, (inst.wmin.y + inst.wmax.y) / 2, (inst.wmin.z + inst.wmax.z) / 2};
}
// selecting: only what a click may select; an invalid Sel when nothing is hit.
static Sel pick_down(Editor& editor, XMFLOAT3 at, bool selecting) {
    Hit hit = pick(editor, XMVectorSet(at.x, at.y + 200, at.z, 1), XMVectorSet(0, -1, 0, 0), -1, -1, false, selecting);
    return hit.inst >= 0 ? Sel{editor.project.inst[hit.inst].list, editor.project.inst[hit.inst].index} : Sel{};
}
static std::vector<Sel> clickable_meshes(Editor& editor, size_t count) {
    std::vector<Sel> found;
    for (const Inst& inst : editor.project.inst) {
        if (found.size() == count)
            break;
        if (inst.list == L_VISUAL && inst.model && !inst.model->surfaces.empty() &&
            pick_down(editor, centre_of(inst), true) == Sel{inst.list, inst.index})
            found.push_back({inst.list, inst.index});
    }
    return found;
}
static int shown_count(const Editor& editor) {
    int shown = 0;
    for (const Inst& inst : editor.project.inst)
        shown += inst_shown(editor, inst);
    return shown;
}

static void test_freeze_and_hide(OutlinerTest& test, const Sel& mesh) {
    Editor& editor = test.editor;
    XMFLOAT3 at = centre_of(*inst_of(editor.project, mesh.list, mesh.index));
    set_frozen(editor, {mesh}, true);
    bool frozenSkipped = !(pick_down(editor, at, true) == mesh);
    bool stillSurface = pick_down(editor, at, false) == mesh;
    check(test, last_command(editor) == "Freeze" && frozenSkipped && stillSurface,
          "\"Freeze\": a click no longer selects the mesh, placing still lands on it");
    set_frozen(editor, {mesh}, false);
    check(test, pick_down(editor, at, true) == mesh, "\"Unfreeze\": a click selects it again");
    set_hidden(editor, test.renderer, {mesh}, true);
    const Inst* inst = inst_of(editor.project, mesh.list, mesh.index);
    check(test, last_command(editor) == "Hide" && !inst_shown(editor, *inst) && !(pick_down(editor, at, false) == mesh),
          "\"Hide\": the mesh is not drawn and not hit");
    set_hidden(editor, test.renderer, {mesh}, false);
    check(test, inst_shown(editor, *inst_of(editor.project, mesh.list, mesh.index)), "\"Show\": drawn again");
}
static void test_groups(OutlinerTest& test, const Sel& member, const Sel& other) {
    Editor& editor = test.editor;
    make_group(editor, {member, other}, kGroup);
    XMFLOAT3 at = centre_of(*inst_of(editor.project, member.list, member.index));
    select_clicked(editor, pick_down(editor, at, true), false);
    check(test, editor.selSet.size() == 2 && is_selected(editor, other.list, other.index) && editor.sel == member,
          "\"Group\": a click on one member selects both, the clicked one primary");
    enter_group(editor, kGroup);
    select_clicked(editor, pick_down(editor, at, true), false);
    check(test, editor.selSet.size() == 1 && editor.sel == member, "inside the group a click selects one member");
    leave_group(editor);
    check(test, editor.selSet.size() == 2 && editor.sel == member && editor.openGroup.empty(),
          "leaving the group selects the whole group again");
}
static void test_isolation(OutlinerTest& test, const Sel& kept, const Sel& other) {
    Editor& editor = test.editor;
    int before = shown_count(editor);
    select_only(editor, kept);
    toggle_isolation(editor, test.renderer);
    XMFLOAT3 otherAt = centre_of(*inst_of(editor.project, other.list, other.index));
    bool isolated = shown_count(editor) == 1 && !(pick_down(editor, otherAt, true) == other);
    toggle_isolation(editor, test.renderer);
    check(test, isolated && shown_count(editor) == before && pick_down(editor, otherAt, true) == other,
          "isolation draws only the selection (1 of " + std::to_string(before) + "), ended all " +
              std::to_string(before) + " again");
}
static void check_undo_redo(OutlinerTest& test, const std::string& what, const std::function<void()>& apply,
                            const std::function<bool()>& applied) {
    Editor& editor = test.editor;
    int doneBefore = editor.project.history.done;
    std::vector<uint8_t> before = project_bytes(editor);
    apply();
    std::vector<uint8_t> after = project_bytes(editor);
    bool one = editor.project.history.done == doneBefore + 1;
    bool done = applied();
    undo(editor, test.renderer);
    bool undone = project_bytes(editor) == before;
    redo(editor, test.renderer);
    bool redone = project_bytes(editor) == after;
    check(test, one && done && after != before && undone && redone,
          what + ": \"" + last_command(editor) + "\"" + (done ? "" : " NOT APPLIED") +
              (undone ? ", undo gives the bytes before" : ", UNDO DIFFERS") +
              (redone ? ", redo the bytes after" : ", REDO DIFFERS"));
}
static void test_multi_edit(OutlinerTest& test, const std::vector<Sel>& meshes) {
    Editor& editor = test.editor;
    std::vector<std::array<float, 3>> start(meshes.size());
    for (size_t at = 0; at < meshes.size(); at++)
        getv(obj(editor.project, meshes[at].list, meshes[at].index), "position", start[at].data());
    const float height = start[0][1] + 3.25f;
    check_undo_redo(
        test, "height of 3 meshes",
        [&] {
            select_set(editor, meshes);
            begin_command(editor.project, "Edit position");
            hold_selection(editor);
            set_held_component(editor, test.renderer, TF_POSITION, 1, height);
        },
        [&] {
            bool kept = true;
            for (size_t at = 0; at < meshes.size(); at++) {
                float position[3];
                getv(obj(editor.project, meshes[at].list, meshes[at].index), "position", position);
                kept &= position[0] == start[at][0] && position[1] == height && position[2] == start[at][2];
            }
            return kept;
        });
    bc::Node* clientNode = obj(editor.project, L_CLIENT, 0);
    bc::Node* meshNode = obj(editor.project, meshes[0].list, meshes[0].index);
    std::vector<PeerField> fields = child_peers({clientNode, meshNode});
    auto only = std::find_if(fields.begin(), fields.end(), [](const PeerField& field) {
        uint8_t kind = field.peers[0]->kind();
        return field.peers.size() == 1 &&
               (kind == bc::BOOL || kind == bc::INT || kind == bc::FLOAT || kind == bc::STRING);
    });
    check(test, only != fields.end(), "a field only the client object has");
    if (only == fields.end())
        return;
    std::string name = only->name;
    bc::Node meshBefore = *meshNode;
    check_undo_redo(
        test, "\"" + name + "\" on a client object and a mesh",
        [&] {
            begin_command(editor.project, "Edit " + name);
            bc::Node& field = *only->peers[0];
            if (field.kind() == bc::FLOAT)
                field.set_float(field.as_float() + 0.5f);
            else if (field.kind() == bc::STRING)
                field.set_text(field.text() + "_edited");
            else
                field.val ^= 1;  // a flag turned, a number changed
            copy_value(field, only->peers);
        },
        [&] {
            const bc::Node* mesh = obj(editor.project, meshes[0].list, meshes[0].index);
            return mesh->kids.size() == meshBefore.kids.size() && !mesh->child(name);
        });
}
static void test_bookmark(OutlinerTest& test, const std::string& map, const std::vector<Sel>& layered) {
    Editor& editor = test.editor;
    move_to_layer(editor, layered, kLayer);
    Camera stored = test.renderer.cam;
    stored.pos = {12.5f, 40.25f, -7.75f};
    stored.yaw = 1.25f;
    stored.pitch = -0.375f;
    store_bookmark(editor, stored, 3);
    bool named = last_command(editor) == "Store bookmark 3";
    bool saved = save_project(editor);
    test.renderer.cam.pos = {0, 0, 0};
    bool reopened = open_project(editor, test.renderer, map);
    Camera recalled = test.renderer.cam;
    bool found = recall_bookmark(editor, recalled, 3);
    check(test,
          named && saved && reopened && found && recalled.pos.x == stored.pos.x && recalled.pos.y == stored.pos.y &&
              recalled.pos.z == stored.pos.z && recalled.yaw == stored.yaw && recalled.pitch == stored.pitch,
          "bookmark 3: stored as a command, saved, the map reloaded, recalled exactly");
    check(test,
          group_members(editor.project, kGroup).size() == 2 &&
              layer_members(editor.project, kLayer).size() == layered.size() && editor.project.history.done == 0,
          "the group and the layer kept through the reload; the reloaded map has no history");
}
static void draw_picture(OutlinerTest& test, const std::vector<Sel>& meshes, const fs::path& out) {
    Editor& editor = test.editor;
    set_hidden(editor, test.renderer, {meshes[2]}, true);
    set_frozen(editor, {meshes[1]}, true);
    select_set(editor, group_members(editor.project, kGroup));
    OutlinerUi& outliner = test.ui.outliner;
    outliner.open = {outliner_key(L_VISUAL), outliner_key(L_VISUAL, kLayer), outliner_key(L_VISUAL, kLayer, kGroup)};
    outliner.openRevision++;
    outliner.shownSel = editor.sel;  // no scrolling: the picture shows the top of the tree
    start_offscreen_ui(test.editor, test.renderer, test.ui);
    draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out, kTestWidth, kTestHeight);
}

// The overlay must be the test's own: the test saves the map.
int cli_outliner_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    OutlinerTest test{editor, renderer, ui};
    std::vector<Sel> meshes;
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    editor.settings.workspaces = {
        Workspace{"offscreen check", editor.settings.game069.u8string(), editor.settings.game047.u8string()}};
    editor.settings.wsOpen = 0;  // the panels are drawn once a game folder is open
    if (opened)
        meshes = clickable_meshes(editor, 3);
    check(test, opened && meshes.size() == 3, "open " + args.project + ", 3 meshes a click from above selects");
    if (meshes.size() == 3) {
        test_freeze_and_hide(test, meshes[0]);
        test_groups(test, meshes[0], meshes[1]);
        test_isolation(test, meshes[0], meshes[1]);
        test_multi_edit(test, meshes);
        test_bookmark(test, args.project, meshes);
        draw_picture(test, meshes, args.out.wstring() + L".bmp");
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}

// The Outliner at its first-use size: about 25 rows on screen.
static constexpr UINT kBenchWidth = 1600;
static constexpr UINT kBenchHeight = 900;

static double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
static double outliner_frame(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::GetIO().DisplaySize = ImVec2((float)kBenchWidth, (float)kBenchHeight);
    ImGui::NewFrame();
    auto start = std::chrono::steady_clock::now();
    ui_outliner(editor, renderer, ui, (float)kBenchHeight, 0);
    double milliseconds = ms_since(start);
    ImGui::Render();
    return milliseconds;
}
static FrameTimes time_builds(Editor& editor, const std::string& search, unsigned kinds, int runs) {
    OutlinerFilter filter;
    filter.query = parse_search(search);
    filter.kinds = kinds;
    std::set<std::string> open;
    for (int list = 0; list < L_COUNT; list++)
        open.insert(outliner_key(list));
    FrameTimes times;
    for (int run = 0; run < runs; run++) {
        auto start = std::chrono::steady_clock::now();
        OutlinerTree tree = build_outliner_tree(editor.project, filter, open);
        times.milliseconds.push_back(ms_since(start));
    }
    return times;
}
static std::string time_panel(Editor& editor, Renderer& renderer, UiState& ui) {
    OutlinerUi& outliner = ui.outliner;
    outliner = {};
    for (int list = 0; list < L_COUNT; list++)
        outliner.open.insert(outliner_key(list));
    FrameTimes still, jumping, inView;
    for (int frame = 0; frame < 200; frame++)
        still.milliseconds.push_back(outliner_frame(editor, renderer, ui));
    size_t objects = editor.project.inst.size();
    for (int frame = 0; frame < 200; frame++) {
        if (frame % 10 == 0) {
            const Inst& inst = editor.project.inst[(size_t)(frame / 10 * 7919) % objects];
            select_only(editor, {inst.list, inst.index});
        }
        jumping.milliseconds.push_back(outliner_frame(editor, renderer, ui));
    }
    outliner.inView = true;
    for (int frame = 0; frame < 100; frame++) {
        renderer.cam.yaw = frame * 0.06f;
        XMVECTOR forward = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                                       cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
        XMMATRIX view = XMMatrixLookToLH(XMLoadFloat3(&renderer.cam.pos), forward, XMVectorSet(0, 1, 0, 0));
        XMStoreFloat4x4(&renderer.viewProj,
                        view * XMMatrixPerspectiveFovLH(renderer.fovY, (float)kBenchWidth / kBenchHeight, 0.1f, 4000));
        inView.milliseconds.push_back(outliner_frame(editor, renderer, ui));
    }
    return still.line("  panel, still") + jumping.line("  panel, the selection jumping every 10th frame") +
           inView.line("  panel, in view while the camera turns");
}
static std::string bench_objects(Editor& editor, Renderer& renderer, UiState& ui, const std::string& title) {
    std::string text = title + ": " + std::to_string(editor.project.inst.size()) + " objects\n";
    text += time_builds(editor, "", 0, 20).line("  tree, every list open, no filter");
    text += time_builds(editor, "box !wall", 0, 20).line("  tree, search \"box !wall\"");
    text += time_builds(editor, "", 1u << OK_LIGHT, 20).line("  tree, chip light");
    return text + time_panel(editor, renderer, ui);
}
static void quadruple_objects(Editor& editor, Renderer& renderer) {
    for (int list = 0; list < L_COUNT; list++)
        if (bc::Node* objects = list_node(editor.project, list)) {
            std::vector<bc::Node> copies = objects->kids;
            for (int copy = 0; copy < 3; copy++)
                objects->kids.insert(objects->kids.end(), copies.begin(), copies.end());
        }
    rebuild(editor, renderer);
}

int cli_outliner_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    start_offscreen_ui(editor, renderer, ui);
    std::string report = "Outliner, " + std::to_string(kBenchWidth) + " x " + std::to_string(kBenchHeight) + ", map " +
                         args.project + "\n";
    report += bench_objects(editor, renderer, ui, "the map");
    quadruple_objects(editor, renderer);
    report += bench_objects(editor, renderer, ui, "the map four times over");
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return 0;
}
