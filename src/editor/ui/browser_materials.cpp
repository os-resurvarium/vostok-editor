#include "ui/browser_materials.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/decals.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "ui/browser_models.h"
#include "ui/ui.h"

static const int kMaxMaterialPicture = 1024;

static void pane_toolbar(Editor& editor, MaterialPane& pane) {
    int shape = (int)pane.shape;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
    if (ImGui::BeginCombo("##shape", shape_word(pane.shape))) {
        for (int option = 0; option < MS_SHAPE_COUNT; option++)
            if (ImGui::Selectable(shape_word((MaterialShape)option), option == shape))
                pane.shape = (MaterialShape)option;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    static const char* const kBackgrounds[] = {"grey", "sky", "map light"};
    int background = (int)pane.options.background;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##background", &background, kBackgrounds, editor.project.loaded ? 3 : 2))
        pane.options.background = (PreviewBackground)background;
}

// side: its width in the details column; framed when the material or shape changes.
void material_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    MaterialPane& pane = ui.browser.materials;
    ModelPreview& preview = renderer.materialPreview;
    material_preview_show(editor.vfs, renderer, preview, asset.name, pane.shape);
    if (pane.framedFor != preview.name) {
        frame_shape(pane.orbit, preview.model, pane.shape);
        pane.framedFor = preview.name;
    }
    pane.options.autoRotate = false;
    int pixels = std::clamp((int)side / 32 * 32, 64, kMaxMaterialPicture);
    PreviewLight light = preview_pane_light(editor, renderer, pane.options.background);
    ID3D11ShaderResourceView* picture = preview_draw(renderer, preview, pane.orbit, pane.options, light, pixels);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)picture, {side, side});
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("material preview", {side, side},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    if (orbit_mouse(pane.orbit, side, nullptr))
        pane.framedFor.clear();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("drag: turn, middle drag: pan, wheel: zoom, double-click: frame again");
    if (asset.stage == "not drawn")
        ImGui::GetWindowDrawList()->AddText({origin.x + 4, origin.y + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            "not drawn by the editor (no stage it draws)");
    pane_toolbar(editor, pane);
}

static void texture_list(Editor& editor, UiState& ui, const Asset& asset) {
    std::string label = "Textures (" + std::to_string(asset.textures.size()) + ")###textures";
    if (!ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    for (const std::string& name : asset.textures) {
        if (ImGui::Selectable(name.c_str()))
            browser_find(ui.browser, A_TEXTURE, name);
        if (const Asset* texture = find_asset(editor.assets, A_TEXTURE, name))
            ImGui::TextDisabled("    %d x %d %s", texture->width, texture->height, texture->format.c_str());
        else
            ImGui::TextDisabled("    not in the game files");
    }
    ImGui::TreePop();
}
static void decal_actions(Editor& editor, Renderer& renderer, const Asset& asset) {
    if (asset.stage != "decal" || !editor.project.loaded)
        return;
    theme::section_header("Decal");
    if (ImGui::Button("Place decal at view centre"))
        place_decal_at_view_centre(editor, renderer, asset.name);
    ImGui::SetItemTooltip("or drag the tile into the 3D view: placed on the surface under the mouse");
    std::vector<Sel> decals = selected_decals(editor);
    ImGui::BeginDisabled(decals.empty());
    std::string label = "Set on selected decals (" + std::to_string(decals.size()) + ")";
    if (ImGui::Button(label.c_str()))
        set_decal_material(editor, renderer, decals, asset.name);
    ImGui::EndDisabled();
    std::vector<Sel> users;
    for (const Sel& user : objects_naming(editor.project, asset.name))
        if (gets(obj(editor.project, user.list, user.index), "game_object_type") == "decal")
            users.push_back(user);
    ImGui::TextDisabled("%d decals of the map use it", (int)users.size());
    if (!users.empty() && ImGui::Button("Select its decals"))
        select_set(editor, users);
}
void material_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    if (!asset.metaKnown)
        return;
    ImGui::TextDisabled("stage: %s", asset.stage.c_str());
    ImGui::TextDisabled("surface: %s", asset.surface.empty() ? "(not described)" : asset.surface.c_str());
    decal_actions(editor, renderer, asset);
    texture_list(editor, ui, asset);
    uses_details(editor, ui, asset_uses(editor, ui.browser.materials.uses, asset));
}
// Other materials have no action: the game has no per-object material.
void material_activate(Editor& editor, Renderer& renderer, const Asset& asset) {
    if (editor.project.loaded && asset.stage == "decal")
        place_decal_at_view_centre(editor, renderer, asset.name);
}
// The Materials tab's selected decal material, else the selected decal's or the one the map's decals use most
// (empty: none).
std::string decal_material_to_place(Editor& editor, const BrowserUi& browser) {
    int selected = browser.selected[A_MATERIAL];
    const std::vector<Asset>& materials = editor.assets.assets[A_MATERIAL];
    if (selected >= 0 && selected < (int)materials.size() && materials[selected].stage == "decal")
        return materials[selected].name;
    return last_decal_material(editor);
}
void pick_decal_material(BrowserUi& browser, const std::string& current) {
    browser.tab = A_MATERIAL;
    browser.tabsReady = false;
    browser.search = "stage:decal";
    browser.chips.clear();
    browser.source = SRC_ALL;
    browser_find(browser, A_MATERIAL, current);
}
void material_menu(Editor& editor, Renderer&, BrowserUi&, const Asset& asset) {
    if (ImGui::MenuItem("Select uses in map", nullptr, false, editor.project.loaded))
        select_set(editor,
                   map_meshes_using(editor.project, models_using(editor.assets, A_MATERIAL, asset.name)).objects);
}
