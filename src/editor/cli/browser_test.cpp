// Headless --browser-test: the asset browser's Models tab on a real map, offscreen.
#include "cli/cli.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/models.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "ui/ui.h"
#include <imgui_internal.h>

static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static const std::string kDropped = "props/cover/plywood_01";
static const std::string kReplacement = "props/electric/mech_cabinet_02";

struct BrowserTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
};

static void check(BrowserTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static bool frames_until(BrowserTest& test, const std::function<bool()>& done) {
    auto started = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - started < std::chrono::minutes(1))
        draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    return done();
}
static int mesh_with_collision(Editor& editor) {
    if (const bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int index = 0; index < (int)visuals->kids.size(); index++)
            if (!paired_collision(editor, index).empty())
                return index;
    return -1;
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static XMFLOAT3 up_after(const float rotation[3]) {
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), rotation_of(rotation)));
    return up;
}

static int test_drop(BrowserTest& test, XMFLOAT3 cursor) {
    Editor& editor = test.editor;
    EditTools& tools = editor.tools;
    tools.snapGrid = true;
    tools.gridStep = 1;
    tools.placeRandomYaw = false;
    tools.placeYaw = 0;
    XMVECTOR rayOrigin = XMVectorSet(cursor.x, cursor.y + 200, cursor.z, 1), rayDir = XMVectorSet(0, -1, 0, 0);
    Hit surface = pick(editor, rayOrigin, rayDir, -1, -1, true);
    int done = editor.project.history.done;
    int dropped = drop_model(editor, test.renderer, kDropped, rayOrigin, rayDir, false);
    check(test,
          dropped >= 0 && editor.project.history.done == done + 1 && last_command(editor) == "Drag in " + kDropped,
          "drag in: one command \"" + last_command(editor) + "\"");
    float position[3] = {0, 0, 0};
    getv(obj(editor.project, L_VISUAL, dropped), "position", position);
    check(test, position[0] == roundf(cursor.x) && position[2] == roundf(cursor.z),
          "placed under the cursor, snapped to the 1 m grid");
    Hit below =
        pick(editor, XMVectorSet(position[0], surface.point.y + 30, position[2], 1), rayDir, L_VISUAL, dropped, true);
    Model* placed = model(editor.vfs, test.renderer, kDropped);
    check(test, below.inst >= 0 && fabsf(position[1] + placed->bmin.y - below.point.y) < 0.01f,
          "its lowest point on the surface");
    check(test, editor.sel == Sel{L_VISUAL, dropped} && editor.selSet.size() == 1, "the dropped model selected");
    return dropped;
}
static void test_align(BrowserTest& test, XMFLOAT3 cursor) {
    Editor& editor = test.editor;
    editor.tools.snapGrid = false;  // the normal where the ray hits
    XMVECTOR rayOrigin = XMVectorSet(cursor.x, cursor.y + 200, cursor.z, 1), rayDir = XMVectorSet(0, -1, 0, 0);
    Hit surface = pick(editor, rayOrigin, rayDir, -1, -1, true);
    Model* placed = model(editor.vfs, test.renderer, kDropped);
    bool alignedOk = place_spot(editor, *placed, rayOrigin, rayDir, true);
    XMFLOAT3 aligned = up_after(editor.tools.ghostRotation);
    bool uprightOk = place_spot(editor, *placed, rayOrigin, rayDir, false);
    XMFLOAT3 upright = up_after(editor.tools.ghostRotation);
    float along = aligned.x * surface.normal.x + aligned.y * surface.normal.y + aligned.z * surface.normal.z;
    check(test, alignedOk && uprightOk && along > 0.999f && upright.y > 0.9999f,
          "Alt aligns the model to the surface normal, without it the model stands upright");
    editor.tools.snapGrid = true;
    editor.tools.ghostOk = false;
}

static std::array<float, 9> transform_of(Editor& editor, int mesh) {
    std::array<float, 9> transform{0, 0, 0, 0, 0, 0, 1, 1, 1};
    const bc::Node* object = obj(editor.project, L_VISUAL, mesh);
    getv(object, "position", &transform[0]);
    getv(object, "rotation", &transform[3]);
    getv(object, "scale", &transform[6]);
    return transform;
}
static void test_replace(BrowserTest& test, int mesh, int dropped) {
    Editor& editor = test.editor;
    Renderer& renderer = test.renderer;
    check(test, obj(editor.project, L_RESPAWN, 0) != nullptr, "a respawn point for the mixed selection");
    select_set(editor, {{L_VISUAL, dropped}, {L_VISUAL, mesh}, {L_RESPAWN, 0}});
    std::array<float, 9> meshBefore = transform_of(editor, mesh), droppedBefore = transform_of(editor, dropped);
    std::vector<uint8_t> before = project_bytes(editor);
    int done = editor.project.history.done;
    ReplaceCount count = replace_models(editor, renderer, sel_list(editor), kReplacement);
    std::vector<uint8_t> after = project_bytes(editor);
    check(test, count.replaced == 2 && count.skipped == 1 && editor.project.history.done == done + 1,
          "replace selected: one command \"" + last_command(editor) + "\", 2 meshes replaced, 1 object left alone (" +
              editor.log.status + ")");
    bool models = object_model(obj(editor.project, L_VISUAL, mesh)) == kReplacement &&
                  object_model(obj(editor.project, L_VISUAL, dropped)) == kReplacement;
    bool kept = transform_of(editor, mesh) == meshBefore && transform_of(editor, dropped) == droppedBefore;
    check(test, models && kept, "both meshes show the new model, their transforms kept");
    std::vector<int> pairs = paired_collision(editor, mesh);
    bool swapped = !pairs.empty();
    for (int pair : pairs)
        swapped &= object_model(obj(editor.project, L_COLLISION, pair)) == kReplacement;
    check(test, swapped, "the collision of the mesh swapped with it (" + std::to_string(pairs.size()) + " objects)");
    undo(editor, renderer);
    bool undone = project_bytes(editor) == before;
    redo(editor, renderer);
    check(test, undone && project_bytes(editor) == after, "undo gives the bytes before, redo the bytes after");
}

static void test_find(BrowserTest& test) {
    BrowserUi& browser = test.ui.browser;
    Renderer& renderer = test.renderer;
    browser.tab = A_TEXTURE;
    browser.tabsReady = false;
    browser.search = "no_such_asset_anywhere";
    frames_until(test, [&] { return browser.rows.empty(); });
    browser_find(browser, A_MODEL, kReplacement);
    const Asset* asset = find_asset(test.editor.assets, A_MODEL, kReplacement);
    int wanted = asset ? (int)(asset - test.editor.assets.assets[A_MODEL].data()) : -2;
    bool shown = frames_until(test, [&] {
        return browser.findName.empty() && asset &&
               renderer.thumbs.memory.find(thumb_key(*asset), renderer.thumbs.frame);
    });
    bool listed = std::find(browser.rows.begin(), browser.rows.end(), wanted) != browser.rows.end();
    check(test,
          shown && browser.tab == A_MODEL && browser.search.empty() && browser.selected[A_MODEL] == wanted && listed,
          "Find in browser: the Models tab, the hiding search cleared, the model selected and its tile on screen");
    browser.search = "mech_cabinet";
    browser.selected[A_MODEL] = -1;
    browser_find(browser, A_MODEL, kReplacement);
    frames_until(test, [&] { return browser.findName.empty(); });
    check(test, browser.search == "mech_cabinet" && browser.selected[A_MODEL] == wanted,
          "Find in browser keeps a search that shows the model");
}
static void test_preview(BrowserTest& test) {
    ModelPreview& preview = test.renderer.preview;
    ModelPane& pane = test.ui.browser.models;
    pane.options.wireframe = true;
    pane.options.collision = true;
    pane.options.bounds = true;
    pane.options.human = true;
    bool loaded = frames_until(test, [&] {
        return preview.loaded && preview.name == kReplacement && pane.info.done && preview.collisionVertices > 0;
    });
    check(test, loaded && !preview.drawn.empty(),
          "preview of " + kReplacement + ": " + std::to_string(preview.model.surfaces.size()) + " surfaces, " +
              std::to_string(pane.info.lods.size()) + " LODs, " + std::to_string(pane.info.materials.size()) +
              " materials, " + std::to_string(pane.info.typeTriangles.size()) + " surface types, overlays drawn");
}
static void test_map_uses(BrowserTest& test, const std::string& model, const std::string& map) {
    const MapUseIndex& uses = test.editor.mapUses;
    bool ready = frames_until(test, [&] { return uses.ready(); });
    std::vector<std::string> maps = uses.maps_placing(model);
    check(test, ready && std::find(maps.begin(), maps.end(), map) != maps.end(),
          "cross-map index of " + std::to_string(uses.map_count()) + " maps: " + model + " placed in " +
              std::to_string(maps.size()) + ", " + map + " among them");
}
static void test_docking(BrowserTest& test) {
    draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 3);
    ImGuiWindow* window = ImGui::FindWindowByName(kBrowserTitle);
    bool docked = window && window->DockIsActive && window->DockNode &&
                  ImGui::DockNodeGetRootNode(window->DockNode)->ID == test.ui.dockspace;
    size_t size = 0;
    const char* saved = ImGui::SaveIniSettingsToMemory(&size);
    std::string ini(saved, size);
    // The layout file names a window by its id, the title from "###" on.
    size_t section = ini.find(std::string("[Window][") + strstr(kBrowserTitle, "###") + "]");
    bool kept = section != std::string::npos && ini.find("DockId=", section) != std::string::npos &&
                ini.find("[Docking][Data]") != std::string::npos;
    check(test, docked && kept, "the browser docked into the window's dock space, the layout ini keeps it");
}

static void run_browser_test(BrowserTest& test, const std::string& map) {
    Editor& editor = test.editor;
    std::string shippedModel = object_model(obj(editor.project, L_VISUAL, 0));
    int mesh = mesh_with_collision(editor);
    check(test, mesh >= 0, "a mesh with paired collision");
    XMFLOAT3 spot{0, 0, 0};
    getv(obj(editor.project, L_VISUAL, mesh), "position", &spot.x);
    test.ui.browser.shown = true;
    bool indexed = frames_until(test, [&] { return editor.assets.stage == IX_DONE; });
    check(test, indexed, "the asset index of " + std::to_string(editor.assets.assets[A_MODEL].size()) + " models");
    int dropped = test_drop(test, {spot.x + 7.3f, spot.y, spot.z + 4.6f});
    test_align(test, {spot.x - 6.2f, spot.y, spot.z + 3.1f});
    if (dropped >= 0)
        test_replace(test, mesh, dropped);
    test_find(test);
    test_preview(test);
    test_map_uses(test, shippedModel, map);
    test_docking(test);
}

int cli_browser_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    BrowserTest test{editor, renderer, ui};
    if (args.vfsOk && open_project(editor, renderer, args.project)) {
        editor.settings.workspaces = {
            Workspace{"offscreen check", editor.settings.game069.u8string(), editor.settings.game047.u8string()}};
        editor.settings.wsOpen = 0;
        start_offscreen_ui(editor, renderer, ui);
        check(test, true, "open " + args.project);
        run_browser_test(test, args.project);
    } else
        check(test, false, "open " + args.project);
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
