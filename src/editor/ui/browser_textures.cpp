#include "ui/browser_textures.h"
#include "app/editor.h"
#include "browser/model_info.h"
#include "browser/texture_preview.h"
#include "browser/thumbnails.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "ui/ui.h"

static const double kLoadBudgetMs = 3;
static const int kMaxTexturePicture = 1024;

const AssetUses& asset_uses(Editor& editor, AssetUses& uses, const Asset& asset) {
    std::string stamp = asset.name + "|" + std::to_string(editor.assets.stage) + "|" + editor.project.name + "|" +
                        std::to_string(editor.project.history.revision);
    if (uses.usesFor == stamp)
        return uses;
    uses.usesFor = stamp;
    uses.materials = asset.kind == A_TEXTURE ? materials_naming(editor.assets, asset.name) : std::vector<std::string>{};
    uses.models = models_using(editor.assets, asset.kind, asset.name);
    uses.map = editor.project.loaded ? map_meshes_using(editor.project, uses.models) : MapUses{};
    return uses;
}
static void name_tree(UiState& ui, const char* what, const std::vector<std::string>& names, AssetKind kind) {
    std::string label = std::string(what) + " (" + std::to_string(names.size()) + ")###" + what;
    if (names.empty()) {
        ImGui::TextDisabled("%s: none", what);
        return;
    }
    if (!ImGui::TreeNode(label.c_str()))
        return;
    ImGuiListClipper clipper;  // a texture of the ground can be used by hundreds of models
    clipper.Begin((int)names.size());
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
            if (ImGui::Selectable(names[row].c_str()))
                browser_find(ui.browser, kind, names[row]);
    ImGui::TreePop();
}
void uses_details(Editor& editor, UiState& ui, const AssetUses& uses) {
    if (editor.assets.stage < IX_DONE)
        ImGui::TextDisabled("reading the index: the uses are complete when it is done");
    if (!uses.materials.empty() || ui.browser.tab == A_TEXTURE)
        name_tree(ui, "Used by materials", uses.materials, A_MATERIAL);
    name_tree(ui, "Used by models", uses.models, A_MODEL);
    if (!editor.project.loaded)
        return;
    ImGui::TextDisabled("this map: %d meshes, %d of them terrain", (int)uses.map.objects.size(), uses.map.terrain);
    std::string select = "Select uses in map (" + std::to_string(uses.map.objects.size()) + ")";
    ImGui::BeginDisabled(uses.map.objects.empty());
    if (ImGui::Button(select.c_str()))
        select_set(editor, uses.map.objects);
    ImGui::EndDisabled();
}

// Call right after the picture item.
static void picture_input(TextureView& view, const DdsInfo& info, ImVec2 origin, float side) {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);  // the wheel zooms instead of scrolling the column
    ImGuiIO& io = ImGui::GetIO();
    int width = (int)info.width;
    int height = (int)info.height;
    if (ImGui::IsItemHovered() && io.MouseWheel != 0)
        texture_view_zoom(view, io.MouseWheel, (io.MousePos.x - origin.x) / side, (io.MousePos.y - origin.y) / side,
                          width, height);
    bool dragging =
        ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0);
    if (ImGui::IsItemActive() && dragging)
        texture_view_pan(view, io.MouseDelta.x, io.MouseDelta.y, side, width, height);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        view.zoom = 1;
        view.panX = view.panY = 0;
    }
}
static void view_controls(TextureView& view, const DdsInfo& info) {
    static const char* const kChannels[] = {"RGB", "R", "G", "B", "A"};
    for (int channel = 0; channel < 5; channel++) {
        if (channel)
            ImGui::SameLine();
        if (ImGui::RadioButton(kChannels[channel], view.channel == channel))
            view.channel = (TextureChannel)channel;
    }
    ImGui::Checkbox("alpha as checkerboard", &view.alphaChecker);
    ImGui::SameLine();
    ImGui::Checkbox("3x3 tiles", &view.tiled);
    int levels = std::max(1, (int)info.mips);
    view.mip = std::clamp(view.mip, 0, levels - 1);
    char label[64];
    snprintf(label, sizeof label, "mip %%d: %u x %u", std::max(1u, info.width >> view.mip),
             std::max(1u, info.height >> view.mip));
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("##mip", &view.mip, 0, levels - 1, label, ImGuiSliderFlags_AlwaysClamp);
}
static void picture_label(const TexturePreview& preview, ImVec2 origin) {
    char text[96] = "";
    if (preview.failed)
        snprintf(text, sizeof text, "cannot show this texture (format or size)");
    else if (!preview.loaded)
        snprintf(text, sizeof text, "reading %d %%",
                 preview.needed ? (int)(100 * preview.bytes.size() / preview.needed) : 0);
    if (text[0])
        ImGui::GetWindowDrawList()->AddText({origin.x + 4, origin.y + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            text);
}

// The whole file is read a part per frame; until then the thumbnail shows.
void texture_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    TexturePane& pane = ui.browser.textures;
    TexturePreview& preview = renderer.texturePreview;
    texture_preview_show(preview, asset.name, asset.file);
    texture_preview_load(editor.vfs, renderer, preview, deadline_in(kLoadBudgetMs));
    if (pane.viewFor != asset.name) {
        pane.view.zoom = 1;
        pane.view.panX = pane.view.panY = 0;
        pane.view.mip = 0;
        pane.viewFor = asset.name;
    }
    int pixels = std::clamp((int)side / 32 * 32, 64, kMaxTexturePicture);
    ID3D11ShaderResourceView* picture = texture_preview_draw(editor.log, renderer, preview, pane.view, pixels);
    if (!preview.loaded)
        if (ID3D11ShaderResourceView* thumb = thumb_find(renderer.thumbs, asset))
            picture = thumb;
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)picture, {side, side});
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("texture preview", {side, side},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    picture_input(pane.view, preview.info, origin, side);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("wheel: zoom, drag: pan, double-click: fit");
    picture_label(preview, origin);
    view_controls(pane.view, preview.info);
}

void texture_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    const DdsInfo& info = renderer.texturePreview.info;
    if (renderer.texturePreview.name == asset.name && info.valid)
        ImGui::TextDisabled("%u x %u %s%s, %u mip levels, %s of video memory", info.width, info.height,
                            info.formatName.c_str(), info.cube ? " cube map (first face shown)" : "", info.mips,
                            memory_text(texture_memory(asset.width, asset.height, asset.format)).c_str());
    uses_details(editor, ui, asset_uses(editor, ui.browser.textures.uses, asset));
}
void texture_menu(Editor& editor, Renderer&, BrowserUi&, const Asset& asset) {
    if (ImGui::MenuItem("Select uses in map", nullptr, false, editor.project.loaded))
        select_set(editor,
                   map_meshes_using(editor.project, models_using(editor.assets, A_TEXTURE, asset.name)).objects);
}
