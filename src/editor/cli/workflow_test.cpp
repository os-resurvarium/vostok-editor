// Headless --workflow-test: the workflow tools on a real map, offscreen.
#include "cli/cli.h"
#include "app/command_registry.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "project/align.h"
#include "project/field_defaults.h"
#include "project/project.h"
#include "project/value_clipboard.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/measure.h"
#include "tools/picking.h"
#include "ui/ui.h"

static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;

struct WorkflowTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
};

static void check(WorkflowTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static int find_result(const std::vector<PaletteItem>& results, PaletteKind kind, const std::string& label) {
    for (int index = 0; index < (int)results.size(); index++)
        if (results[index].kind == kind && results[index].label == label)
            return index;
    return -1;
}

static void test_palette(WorkflowTest& test) {
    Editor& editor = test.editor;
    auto results = [&](const std::string& query) {
        return palette_results(editor, test.renderer, test.ui, query, 50);
    };
    std::vector<PaletteItem> save = results("save");
    check(test, !save.empty() && save[0].kind == PK_COMMAND && save[0].label == "Save",
          "\"save\": the command Save comes first");
    std::vector<PaletteItem> history = results("undo hist");
    check(test, find_result(history, PK_SETTING, "Undo history") == 0, "\"undo hist\": the Undo history window first");
    std::vector<PaletteItem> tinCan = results("tin can");
    int asset = find_result(tinCan, PK_ASSET, "props/garbage/prop_tin_can");
    check(test, asset >= 0 && asset < 5, "\"tin can\": the model props/garbage/prop_tin_can among the first five");
    std::vector<PaletteItem> filtered = results("t:texture tin_can");
    bool texturesOnly = !filtered.empty();
    for (const PaletteItem& item : filtered)
        texturesOnly &= item.kind == PK_ASSET && item.assetKind == A_TEXTURE;
    check(test, texturesOnly, "\"t:texture tin_can\": only textures (" + std::to_string(filtered.size()) + ")");
    const Inst* light = nullptr;
    for (const Inst& inst : editor.project.inst)
        if (!light && inst.list == L_CLIENT && !inst.label.empty())
            light = &inst;
    std::vector<PaletteItem> objects = light ? results(light->label) : std::vector<PaletteItem>{};
    int object = light ? find_result(objects, PK_OBJECT, light->label) : -1;
    if (object >= 0)
        palette_pick(editor, test.renderer, test.ui, objects[object]);
    check(test,
          object >= 0 && editor.selSet.size() == 1 && editor.sel.list == objects[object].object.list &&
              editor.sel.index == objects[object].object.index,
          "a client object found by its name; picking it selects it");
    bool fog = test.renderer.view.fog;
    std::vector<PaletteItem> fogResults = results("fog");
    int fogItem = find_result(fogResults, PK_SETTING, "Fog");
    if (fogItem >= 0)
        palette_pick(editor, test.renderer, test.ui, fogResults[fogItem]);
    std::vector<PaletteItem> empty = results("");
    check(test, fogItem >= 0 && test.renderer.view.fog != fog && !empty.empty() && empty[0].label == "Fog",
          "the setting Fog picked: switched, and first in the empty palette (recent picks)");
    test.renderer.view.fog = fog;
}

static void test_bindings(WorkflowTest& test, const fs::path& settingsFile) {
    Editor& editor = test.editor;
    CommandRegistry& registry = test.ui.commands;
    int gizmo = find_command(registry, "tools.next_gizmo");
    int save = find_command(registry, "file.save");
    int measure = find_command(registry, "tools.measure");
    set_binding(editor.settings, registry, gizmo, ImGuiMod_Ctrl | ImGuiKey_S);
    set_binding(editor.settings, registry, measure, ImGuiKey_W);
    auto conflicted = [](const CommandRegistry& keys, int first, int second) {
        for (const KeyConflict& conflict : find_conflicts(keys))
            if (std::count(conflict.commands.begin(), conflict.commands.end(), first) &&
                (second < 0 ? !conflict.reserved.empty()
                            : std::count(conflict.commands.begin(), conflict.commands.end(), second) > 0))
                return true;
        return false;
    };
    check(test, conflicted(registry, gizmo, save) && conflicted(registry, measure, -1),
          "gizmo on Ctrl+S: a conflict with Save; measure on W: a conflict with the camera's fly keys");
    Settings written = editor.settings;
    written.settingsFile = settingsFile;
    written.settingsDir = settingsFile.parent_path();
    save_settings(written);
    Settings read;
    read.settingsFile = settingsFile;
    CommandRegistry reloaded;
    register_editor_commands(reloaded);
    apply_bindings(reloaded, load_settings(read) ? read.keyBindings : std::map<std::string, std::string>{});
    check(test,
          reloaded.keys[gizmo] == (ImGuiMod_Ctrl | ImGuiKey_S) && reloaded.keys[measure] == ImGuiKey_W &&
              conflicted(reloaded, gizmo, save) && read.keyBindings.size() == 2,
          "saved and read back: " + std::to_string(read.keyBindings.size()) + " bindings, the conflict found again");
    reset_bindings(editor.settings, registry, measure);
    check(test, registry.keys[measure] == ImGuiKey_M && editor.settings.keyBindings.size() == 1,
          "reset: measure back on M, one binding left");
}

static void test_history_jump(WorkflowTest& test) {
    Editor& editor = test.editor;
    std::vector<std::vector<uint8_t>> states{project_bytes(editor)};
    int start = editor.project.history.done;
    for (int edit = 0; edit < 5; edit++) {
        set_property(editor, test.renderer, L_VISUAL, edit, "position",
                     std::to_string(edit) + ",100," + std::to_string(edit * 2));
        states.push_back(project_bytes(editor));
    }
    undo_to(editor, test.renderer, start + 2);
    bool back = project_bytes(editor) == states[2] && editor.project.history.done == start + 2;
    undo_to(editor, test.renderer, start + 5);
    bool forward = project_bytes(editor) == states[5];
    undo_to(editor, test.renderer, start);
    bool opened = project_bytes(editor) == states[0];
    check(test, back && forward && opened && editor.project.history.savedAt == 0,
          "5 edits: a jump back 3 steps, forward 3, back to the start: byte for byte; saved state marked at the start");
    undo_to(editor, test.renderer, start + 5);
}

static void check_undo_redo(WorkflowTest& test, const std::string& what, const std::function<void()>& apply,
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

static std::pair<Sel, Sel> differing_pair(Editor& editor) {
    const bc::Node* clients = list_node(editor.project, L_CLIENT);
    for (int first = 0; clients && first < (int)clients->kids.size(); first++)
        for (int second = first + 1; second < (int)clients->kids.size() && second < first + 50; second++) {
            const bc::Node& one = clients->kids[first];
            const bc::Node& other = clients->kids[second];
            if (gets(&one, "game_object_type") != gets(&other, "game_object_type"))
                continue;
            std::vector<CopiedValue> values = copy_values(one);
            bool differs = false;
            for (const CopiedValue& value : values)
                if (const bc::Node* field = other.child(value.name))
                    differs |= !(field->val == value.value.val && field->data == value.value.data);
            if (differs)
                return {{L_CLIENT, first}, {L_CLIENT, second}};
        }
    return {};
}
static void test_values(WorkflowTest& test) {
    Editor& editor = test.editor;
    auto [source, target] = differing_pair(editor);
    check(test, source.valid(), "two client objects of one type with different values");
    if (!source.valid())
        return;
    select_only(editor, source);
    copy_selected_values(editor);
    size_t copied = editor.tools.copiedValues.size();
    select_only(editor, target);
    std::string guid = gets(obj(editor.project, target.list, target.index), "guid_path");
    check_undo_redo(
        test, "paste " + std::to_string(copied) + " values onto a client object",
        [&] { paste_selected_values(editor, test.renderer); },
        [&] {
            const bc::Node* pasted = obj(editor.project, target.list, target.index);
            bool equal = gets(pasted, "guid_path") == guid;
            for (const CopiedValue& value : editor.tools.copiedValues)
                if (const bc::Node* field = pasted->child(value.name))
                    equal &= field->val == value.value.val && field->data == value.value.data;
            return equal;
        });
    ShippedMap shipped;
    load_shipped_map(shipped, editor.vfs, editor.project.name);
    const bc::Node* original = shipped_field(shipped, editor.project, target, {"position"});
    set_property(editor, test.renderer, target.list, target.index, "position", "1,2,3");
    check_undo_redo(
        test, "reset position to the shipped value",
        [&] { reset_to_shipped(editor.project, shipped, {target}, {"position"}); },
        [&] {
            const bc::Node* field = obj(editor.project, target.list, target.index)->child("position");
            return original && field && field->data == original->data;
        });
    Sel mesh{L_VISUAL, 10};
    const bc::Node* meshOriginal = shipped_field(shipped, editor.project, mesh, {"scale"});
    set_property(editor, test.renderer, mesh.list, mesh.index, "scale", "2,2,2");
    check_undo_redo(
        test, "reset a mesh's scale to the shipped value (found by its place and model)",
        [&] { reset_to_shipped(editor.project, shipped, {mesh}, {"scale"}); },
        [&] {
            const bc::Node* field = obj(editor.project, mesh.list, mesh.index)->child("scale");
            return meshOriginal && field && field->data == meshOriginal->data;
        });
}

static std::vector<AxisRange> ranges_of(Editor& editor, const std::vector<Sel>& objects, int axis) {
    std::vector<AxisRange> ranges;
    for (const Sel& object : objects) {
        const Inst* inst = inst_of(editor.project, object.list, object.index);
        float low[3] = {inst->wmin.x, inst->wmin.y, inst->wmin.z};
        float high[3] = {inst->wmax.x, inst->wmax.y, inst->wmax.z};
        ranges.push_back({low[axis], high[axis]});
    }
    return ranges;
}
static void test_align(WorkflowTest& test) {
    Editor& editor = test.editor;
    std::vector<Sel> meshes;
    for (const Inst& inst : editor.project.inst)
        if (meshes.size() < 3 && inst.list == L_VISUAL && inst.model && !inst.model->surfaces.empty())
            meshes.push_back({inst.list, inst.index});
    select_set(editor, meshes);
    char text[160];
    check_undo_redo(
        test, "align X low sides of 3 meshes", [&] { align_selection(editor, test.renderer, 0, ALIGN_MIN); },
        [&] {
            std::vector<AxisRange> ranges = ranges_of(editor, meshes, 0);
            bool equal = true;
            for (const AxisRange& range : ranges)
                equal &= fabsf(range.low - ranges[0].low) < 1e-3f;
            snprintf(text, sizeof text, "low sides at %.3f", ranges[0].low);
            return equal;
        });
    test.report += std::string("         ") + text + "\n";
    check_undo_redo(
        test, "distribute 3 meshes along Z", [&] { distribute_selection(editor, test.renderer, 2); },
        [&] {
            std::vector<AxisRange> ranges = ranges_of(editor, meshes, 2);
            std::vector<float> centres;
            for (const AxisRange& range : ranges)
                centres.push_back((range.low + range.high) / 2);
            std::sort(centres.begin(), centres.end());
            snprintf(text, sizeof text, "centres at %.3f, %.3f, %.3f", centres[0], centres[1], centres[2]);
            return fabsf((centres[1] - centres[0]) - (centres[2] - centres[1])) < 1e-3f;
        });
    test.report += std::string("         ") + text + "\n";
}

static void test_measure(WorkflowTest& test) {
    Editor& editor = test.editor;
    std::vector<XMFLOAT3> points;
    for (float offset : {0.f, 20.f, 45.f}) {
        XMFLOAT3 centre{(editor.project.bmin.x + editor.project.bmax.x) / 2 + offset, 2000,
                        (editor.project.bmin.z + editor.project.bmax.z) / 2 + offset / 2};
        Hit hit = pick(editor, XMLoadFloat3(&centre), XMVectorSet(0, -1, 0, 0), -1, -1, true);
        if (hit.inst >= 0)
            points.push_back(hit.point);
    }
    Measurement measurement = measure_points(points);
    bool picked = points.size() == 3;
    auto length = [&](size_t from, size_t to) {
        float dx = points[to].x - points[from].x, dy = points[to].y - points[from].y,
              dz = points[to].z - points[from].z;
        return sqrtf(dx * dx + dy * dy + dz * dz);
    };
    bool equal = picked && fabsf(measurement.distance - length(0, 2)) < 1e-3f &&
                 fabsf(measurement.path - length(0, 1) - length(1, 2)) < 1e-3f &&
                 fabsf(measurement.height - (points[2].y - points[0].y)) < 1e-4f;
    check(test, equal, "measure 3 points on the map: " + measurement_text(measurement, points.size()));
}

static void draw_pictures(WorkflowTest& test, const fs::path& out) {
    UiState& ui = test.ui;
    open_palette(ui);
    ui.palette.query = "barrel";
    draw_ui_frames(test.editor, test.renderer, ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".palette.bmp", kTestWidth, kTestHeight);
    ui.palette.open = false;
    ui.keys.shown = true;
    draw_ui_frames(test.editor, test.renderer, ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".keys.bmp", kTestWidth, kTestHeight);
    ui.keys.shown = false;
}
// The Game view's picture lives through the frame whose draw list holds it: in the frame loop's order, a new size makes
// it before the UI draws, and that frame's gv_render keeps it (it once released it under ImGui: a driver crash).
static void test_game_view_resize(WorkflowTest& test) {
    Renderer& renderer = test.renderer;
    renderer.gameView.shown = true;
    gv_render(test.editor, renderer, test.ui, 0.1f, true);
    renderer.gameView.wantWidth = renderer.gameView.width + 64;
    gv_resize(renderer);
    draw_ui_frames(test.editor, renderer, test.ui, kTestWidth, kTestHeight);  // a new window shows from its second
    ID3D11ShaderResourceView* shown = renderer.gameView.outSrv;
    bool listed = false;
    ImDrawData* drawData = ImGui::GetDrawData();
    for (int listIndex = 0; listIndex < drawData->CmdListsCount; listIndex++)
        for (const ImDrawCmd& command : drawData->CmdLists[listIndex]->CmdBuffer)
            listed |= shown && command.GetTexID() == (ImTextureID)shown;
    if (shown)
        shown->AddRef();
    gv_render(test.editor, renderer, test.ui, 0.1f, true);
    // Our own reference is the last one when gv_render released the picture.
    bool kept = shown && shown->Release() > 0 && renderer.gameView.outSrv == shown;
    renderer.gameView.shown = false;
    renderer.gameView.wantWidth = 0;
    check(test, listed && kept && renderer.gameView.ok,
          "game view resized to " + std::to_string(renderer.gameView.width) +
              ": the frame's draw list shows the new picture and the frame's render keeps it");
}
static void build_index(Editor& editor) {
    while (!index_step(editor.assets, editor.vfs, deadline_in(1000))) {
    }
}

int cli_workflow_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    WorkflowTest test{editor, renderer, ui};
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    editor.settings.workspaces = {
        Workspace{"offscreen check", editor.settings.game069.u8string(), editor.settings.game047.u8string()}};
    editor.settings.wsOpen = 0;  // the panels are drawn once a game folder is open
    check(test, opened, "open " + args.project);
    if (opened) {
        start_offscreen_ui(editor, renderer, ui);
        ensure_commands(editor, ui);
        build_index(editor);
        test_palette(test);
        std::error_code error;
        fs::create_directories(args.out.parent_path() / "workflow_test_data", error);
        test_bindings(test, args.out.parent_path() / "workflow_test_data" / "keys.ini");
        test_history_jump(test);
        test_values(test);
        test_align(test);
        test_measure(test);
        draw_pictures(test, args.out);
        test_game_view_resize(test);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
