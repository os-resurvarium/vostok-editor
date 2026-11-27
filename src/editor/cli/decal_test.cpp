// Headless --decal-test: projected decals on a real map, offscreen.
#include "cli/cli.h"
#include "app/command_registry.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/decals.h"
#include "project/decals.h"
#include "project/multi_edit.h"
#include "project/project.h"
#include "project/value_clipboard.h"
#include "render/capture.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"
#include "ui/ui.h"

static constexpr UINT kTestWidth = 960;
static constexpr UINT kTestHeight = 540;
static const std::string kMaterial = "decals/decal_moss_tile_01";
static const std::string kOtherMaterial = "decals/puddle_rust";
static const int kChangedStep = 24;

struct DecalTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    ScenePicture picture;
    std::string report;
    bool ok = true;
};

static void check(DecalTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
// Nothing selected, so no marker or tint is in the way.
static std::vector<uint8_t> scene(DecalTest& test) {
    test.editor.sel = {};
    test.editor.selSet.clear();
    sel_changed(test.editor);
    return render_scene_picture(test.editor, test.renderer, test.ui, test.picture);
}
// At half the box's depth, where the surface is: left, top, right, bottom.
static std::array<int, 4> decal_rect(const Renderer& renderer, const Decal& decal) {
    std::array<int, 4> rect{(int)kTestWidth, (int)kTestHeight, 0, 0};
    XMMATRIX toScreen = decal_box_to_world(decal) * XMLoadFloat4x4(&renderer.viewProj);
    for (int corner = 0; corner < 4; corner++) {
        XMVECTOR clip =
            XMVector4Transform(XMVectorSet(corner & 1 ? 1.f : -1.f, corner & 2 ? 1.f : -1.f, 0, 1), toScreen);
        float pixelX = (XMVectorGetX(clip) / XMVectorGetW(clip) * 0.5f + 0.5f) * kTestWidth;
        float pixelY = (0.5f - XMVectorGetY(clip) / XMVectorGetW(clip) * 0.5f) * kTestHeight;
        rect = {std::min(rect[0], (int)pixelX), std::min(rect[1], (int)pixelY), std::max(rect[2], (int)pixelX),
                std::max(rect[3], (int)pixelY)};
    }
    return {std::max(rect[0], 0), std::max(rect[1], 0), std::min(rect[2], (int)kTestWidth),
            std::min(rect[3], (int)kTestHeight)};
}
static float changed_share(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second,
                           const std::array<int, 4>& rect) {
    int changed = 0, total = 0;
    for (int row = rect[1]; row < rect[3]; row++)
        for (int column = rect[0]; column < rect[2]; column++) {
            size_t at = ((size_t)row * kTestWidth + column) * 4;
            int step = 0;
            for (int channel = 0; channel < 3; channel++)
                step = std::max(step, abs(first[at + channel] - second[at + channel]));
            changed += step > kChangedStep;
            total++;
        }
    return total ? (float)changed / total : 0;
}
static std::string percent(float share) {
    char text[32];
    snprintf(text, sizeof text, "%.1f %%", share * 100);
    return text;
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static bool undo_redo_exact(DecalTest& test, const std::vector<uint8_t>& before) {
    std::vector<uint8_t> after = project_bytes(test.editor);
    undo(test.editor, test.renderer);
    bool undone = project_bytes(test.editor) == before;
    redo(test.editor, test.renderer);
    bool redone = project_bytes(test.editor) == after;
    return undone && redone;
}
static bc::Node& decal_object(DecalTest& test, int index) {
    return *obj(test.editor.project, L_CLIENT, index);
}

// A flat mesh top that is not terrain (grass would cover the decal), searched on rings 4 m apart.
static Hit flat_mesh_top(Editor& editor) {
    XMFLOAT3 middle{(editor.project.bmin.x + editor.project.bmax.x) / 2, 0,
                    (editor.project.bmin.z + editor.project.bmax.z) / 2};
    for (int ring = 0; ring < 40; ring++)
        for (int step = 0; step < 8 * std::max(ring, 1); step++) {
            float angle = XM_2PI * step / (8 * std::max(ring, 1));
            Hit hit =
                ground_below(editor, middle.x + 4.f * ring * cosf(angle), middle.z + 4.f * ring * sinf(angle), 500);
            if (hit.inst >= 0 && hit.normal.y > 0.95f &&
                editor.project.inst[hit.inst].label.find("terrain") == std::string::npos)
                return hit;
        }
    return Hit{};
}

static int test_place(DecalTest& test, std::vector<uint8_t>& without, std::vector<uint8_t>& with) {
    Editor& editor = test.editor;
    Hit ground = flat_mesh_top(editor);
    std::vector<uint8_t> before = project_bytes(editor);
    int index = ground.inst < 0 ? -1
                                : place_decal(editor, test.renderer, kMaterial, ground.point, ground.normal, 0,
                                              "Place decal " + kMaterial);
    check(test, index >= 0 && last_command(editor) == "Place decal " + kMaterial,
          "placed on " + editor.project.inst[std::max(ground.inst, 0)].label + " as one command \"" +
              last_command(editor) + "\"");
    if (index < 0)
        return -1;
    const bc::Node& object = decal_object(test, index);
    check(test, gets(&object, "decal_material") == kMaterial && getf(&object, "decal_width", 0) == kNewDecalSize,
          "its fields: material, " + std::to_string((int)kNewDecalSize) + " m wide, game_object_type " +
              gets(&object, "game_object_type"));
    frame_selection(editor, test.renderer);
    with = scene(test);
    int drawn = test.renderer.decals.drawn;
    undo(editor, test.renderer);
    without = scene(test);
    check(test, project_bytes(editor) == before, "undo: the project as before, byte for byte");
    redo(editor, test.renderer);
    std::array<int, 4> rect = decal_rect(test.renderer, read_decal(decal_object(test, index)));
    float share = changed_share(without, with, rect);
    check(test, share > 0.2f && drawn > 0,
          "it renders: " + percent(share) + " of its " + std::to_string(rect[2] - rect[0]) + " x " +
              std::to_string(rect[3] - rect[1]) + " px area changed");
    check(test, undo_redo_exact(test, before), "undo / redo of the placing byte for byte");
    return index;
}
static void test_size(DecalTest& test, int index, const std::vector<uint8_t>& placed) {
    for (const char* field : {"decal_width", "decal_height"}) {
        std::vector<uint8_t> before = project_bytes(test.editor);
        begin_command(test.editor.project, "Resize decal");
        set_decal_size(test.editor.project, decal_object(test, index), field, 3.25f);
        refresh(test.editor.project, test.editor.vfs, test.renderer, L_CLIENT, index);
        const bc::Node* node = decal_object(test, index).child(field);
        check(test, node && node->kind() == bc::FLOAT && node->as_float() == 3.25f,
              std::string(field) + " 3.25 (a float now; whole numbers stay ints) as \"" + last_command(test.editor) +
                  "\"");
        check(test, undo_redo_exact(test, before), std::string(field) + ": undo / redo byte for byte");
    }
    std::array<int, 4> rect = decal_rect(test.renderer, read_decal(decal_object(test, index)));
    check(test, changed_share(placed, scene(test), rect) > 0.05f, "the bigger decal draws differently");
}
static void test_material(DecalTest& test, int index, const std::vector<uint8_t>& placed) {
    std::vector<uint8_t> before = project_bytes(test.editor);
    int changed = set_decal_material(test.editor, test.renderer, {{L_CLIENT, index}}, kOtherMaterial);
    check(test, changed == 1 && gets(&decal_object(test, index), "decal_material") == kOtherMaterial,
          "material set to " + kOtherMaterial + " as \"" + last_command(test.editor) + "\"");
    std::array<int, 4> rect = decal_rect(test.renderer, read_decal(decal_object(test, index)));
    check(test, changed_share(placed, scene(test), rect) > 0.05f, "the new material draws differently");
    check(test, undo_redo_exact(test, before), "material: undo / redo byte for byte");
    undo(test.editor, test.renderer);
}
static void test_toggle(DecalTest& test, int index, const std::vector<uint8_t>& without,
                        const std::vector<uint8_t>& placed) {
    CommandContext context{test.editor, test.renderer, test.ui};
    ensure_commands(test.editor, test.ui);
    int command = find_command(test.ui.commands, "view.decals");
    std::array<int, 4> rect = decal_rect(test.renderer, read_decal(decal_object(test, index)));
    run_command(test.ui.commands, command, context);
    float hidden = changed_share(without, scene(test), rect);
    check(test, !test.renderer.view.decals && hidden < 0.05f,
          "View > Projected decals off: " + percent(hidden) + " of the area differs from the map without the decal");
    run_command(test.ui.commands, command, context);
    float shown = changed_share(placed, scene(test), rect);
    check(test, test.renderer.view.decals && shown < 0.01f, "on again: the decal as before (" + percent(shown) + ")");
}
static void test_values(DecalTest& test, int index) {
    Editor& editor = test.editor;
    XMFLOAT3 first = inst_of(editor.project, L_CLIENT, index)->pos;
    Hit ground = ground_below(editor, first.x + 3, first.z, 500);
    int second = place_decal(editor, test.renderer, kOtherMaterial, ground.point, ground.normal, 0, "Place decal");
    select_only(editor, {L_CLIENT, index});
    copy_selected_values(editor);
    select_only(editor, {L_CLIENT, second});
    std::vector<uint8_t> before = project_bytes(editor);
    int pasted = paste_selected_values(editor, test.renderer);
    check(test, pasted > 0 && gets(&decal_object(test, second), "decal_material") == kMaterial,
          "Paste values onto another decal: " + std::to_string(pasted) + " fields, its material now " + kMaterial);
    check(test, undo_redo_exact(test, before), "Paste values: undo / redo byte for byte");
    before = project_bytes(editor);
    begin_command(editor.project, "Edit draw_priority");
    std::vector<bc::Node*> peers{decal_object(test, index).child("draw_priority"),
                                 decal_object(test, second).child("draw_priority")};
    peers[0]->set_int(3);
    copy_value(*peers[0], peers);
    check(test, getf(&decal_object(test, second), "draw_priority", 0) == 3,
          "multi-object edit: draw_priority 3 on both decals in one step");
    check(test, undo_redo_exact(test, before), "multi-object edit: undo / redo byte for byte");
}

int cli_decal_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    DecalTest test{editor, renderer, ui, make_scene_picture(renderer, kTestWidth, kTestHeight)};
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    check(test, opened, "open " + args.project);
    if (opened) {
        std::vector<uint8_t> without, placed;
        int index = test_place(test, without, placed);
        if (index >= 0) {
            fs::path picture = args.out;
            picture += ".bmp";
            write_bmp_pixels(picture, placed, kTestWidth, kTestHeight);
            test_size(test, index, placed);
            test_material(test, index, placed);
            undo(editor, renderer);  // the size, as placed
            undo(editor, renderer);
            test_toggle(test, index, without, placed);
            test_values(test, index);
        }
    }
    release_scene_picture(test.picture);
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
