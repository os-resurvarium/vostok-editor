#include "ui/browser_models.h"
#include "app/editor.h"
#include "project/edits.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/edit_tools.h"
#include "ui/ui.h"

// kSpinPerMs: radians per millisecond.
static const double kPreviewBudgetMs = 3;
static const double kInfoBudgetMs = 1;
static const float kSpinPerMs = 0.0004f;
static const int kMaxPreviewSize = 1024;

void model_activate(Editor& editor, Renderer&, const Asset& asset) {
    start_place_tool(editor.tools, asset.name);
}

static Orbit shown_orbit(const Renderer& renderer, const ModelPane& pane) {
    Orbit shown = pane.orbit;
    if (pane.options.autoRotate)
        shown.yaw += (float)(render_milliseconds(renderer) - pane.spinFrom) * kSpinPerMs;
    return shown;
}
static void settle_spin(const Renderer& renderer, ModelPane& pane) {
    pane.orbit = shown_orbit(renderer, pane);
    pane.spinFrom = render_milliseconds(renderer);
}
static void follow_model(Editor& editor, Renderer& renderer, ModelPane& pane, const Asset& asset) {
    if (pane.info.name != asset.name) {
        model_info_start(pane.info, editor.vfs, asset.name);
        pane.options.lod = 0;
        pane.framedFor.clear();
    }
    pane.options.lod = std::clamp(pane.options.lod, 0, std::max(0, (int)pane.info.lods.size() - 1));
    ModelPreview& preview = renderer.preview;
    preview_show(renderer, preview, asset.name, pane.options.lod == 0 ? -1 : pane.options.lod);
    model_info_step(pane.info, editor.vfs, deadline_in(kInfoBudgetMs));
    bool loaded = preview_load(editor.vfs, renderer, preview, deadline_in(kPreviewBudgetMs));
    if (loaded && (pane.framedFor != asset.name || pane.framedWithHuman != pane.options.human)) {
        XMFLOAT3 low = preview.model.bmin, high = preview.model.bmax;
        if (pane.options.human)
            human_bounds(preview.model, low, high);
        orbit_frame(pane.orbit, low, high);
        pane.framedFor = asset.name;
        pane.framedWithHuman = pane.options.human;
    }
    if (pane.info.done && pane.options.collision) {
        std::vector<uint32_t> colours;
        for (const std::string& type : pane.info.faceTypes)
            colours.push_back(surface_colour(type));
        preview_set_collision(renderer, preview, pane.info.collision, colours);
    }
}
PreviewLight preview_pane_light(Editor& editor, Renderer& renderer, PreviewBackground background) {
    if (background != PB_MAP || !editor.project.loaded)
        return studio_light(background);
    FrameLight frame = frame_light(editor.project, renderer);
    PreviewLight light;
    light.sun = frame.sun;
    light.sunColor = frame.sunOn > 0 ? frame.sunCol : XMFLOAT3{0, 0, 0};
    light.exposure = frame.evMul;
    float ambient = avg_ambient(editor.project) / 0.282095f;  // SH band 0 of an even light
    light.sh[0] = {ambient, ambient, ambient, 0};
    float background4[4] = {frame.fog.x, frame.fog.y, frame.fog.z, 1};
    memcpy(light.background, background4, sizeof light.background);
    return light;
}
// Call right after the picture item. beforeTurn runs before a left-drag turn; true on a double-click (frame again).
bool orbit_mouse(Orbit& orbit, float side, const std::function<void()>& beforeTurn) {
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);  // the wheel zooms instead of scrolling the column
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemHovered() && io.MouseWheel != 0)
        orbit_zoom(orbit, io.MouseWheel);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) {
        if (beforeTurn)
            beforeTurn();
        orbit_turn(orbit, io.MouseDelta.x, io.MouseDelta.y);
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0))
        orbit_pan(orbit, io.MouseDelta.x, io.MouseDelta.y, side);
    return ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
}
static void pane_input(const Renderer& renderer, ModelPane& pane, float side) {
    if (orbit_mouse(pane.orbit, side, [&] { settle_spin(renderer, pane); }))
        pane.framedFor.clear();
}
static void bounds_labels(const Model& model, const Orbit& orbit, ImVec2 origin, float side) {
    XMFLOAT3 low = model.bmin, high = model.bmax;
    XMMATRIX viewProjection = orbit_view_projection(orbit);
    // The middle of the box's edge along each axis (from its lowest corner) and that edge's length.
    XMFLOAT3 middles[3] = {{(low.x + high.x) / 2, low.y, low.z},
                           {low.x, (low.y + high.y) / 2, low.z},
                           {low.x, low.y, (low.z + high.z) / 2}};
    float lengths[3] = {high.x - low.x, high.y - low.y, high.z - low.z};
    for (int axis = 0; axis < 3; axis++) {
        XMVECTOR clip =
            XMVector4Transform(XMVectorSet(middles[axis].x, middles[axis].y, middles[axis].z, 1), viewProjection);
        float depth = XMVectorGetW(clip);
        if (depth <= 0)
            continue;  // behind the camera
        ImVec2 at{origin.x + (XMVectorGetX(clip) / depth * 0.5f + 0.5f) * side,
                  origin.y + (0.5f - XMVectorGetY(clip) / depth * 0.5f) * side};
        char text[32];
        snprintf(text, sizeof text, "%.2f m", lengths[axis]);
        ImGui::GetWindowDrawList()->AddText(at, theme::col(theme::ACCENT), text);
    }
}
static void pane_labels(const ModelPreview& preview, const ModelPane& pane, const Orbit& shown, ImVec2 origin,
                        float side) {
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImVec2 corner{origin.x + 4, origin.y + 2};
    ImU32 textColour = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    if (!preview.loaded) {
        char text[64];
        snprintf(text, sizeof text, "loading %zu of %zu surfaces", preview.nextPart, preview.parts.surfaces.size());
        drawList->AddText(corner, textColour, text);
    } else if (preview.model.surfaces.empty())
        drawList->AddText(corner, textColour, "no static mesh (skinned or empty model)");
    else if (pane.options.bounds)
        bounds_labels(preview.model, shown, origin, side);
}
static void pane_toolbar(Editor& editor, const Renderer& renderer, ModelPane& pane) {
    PreviewOptions& options = pane.options;
    bool turning = options.autoRotate;
    if (theme::toggle("turn", &turning)) {
        settle_spin(renderer, pane);
        options.autoRotate = turning;
    }
    ImGui::SameLine();
    theme::toggle("wire", &options.wireframe);
    ImGui::SameLine();
    theme::toggle("collision", &options.collision);
    theme::toggle("bounds", &options.bounds);
    ImGui::SameLine();
    theme::toggle("1.8 m figure", &options.human);
    const std::vector<ModelLod>& lods = pane.info.lods;
    if (lods.size() > 1) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        std::string current = "LOD " + std::to_string(options.lod);
        if (ImGui::BeginCombo("##lod", current.c_str())) {
            for (int lod = 0; lod < (int)lods.size(); lod++)
                if (ImGui::Selectable(("LOD " + std::to_string(lod)).c_str(), lod == options.lod))
                    options.lod = lod;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }
    static const char* const kBackgrounds[] = {"grey", "sky", "map light"};
    int background = (int)options.background;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##background", &background, kBackgrounds, editor.project.loaded ? 3 : 2))
        options.background = (PreviewBackground)background;
}

// side: its width in the details column.
void model_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    ModelPane& pane = ui.browser.models;
    follow_model(editor, renderer, pane, asset);
    int pixels = std::clamp((int)side / 32 * 32, 64, kMaxPreviewSize);
    Orbit shown = shown_orbit(renderer, pane);
    PreviewLight light = preview_pane_light(editor, renderer, pane.options.background);
    ID3D11ShaderResourceView* picture = preview_draw(renderer, renderer.preview, shown, pane.options, light, pixels);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)picture, {side, side});
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("preview", {side, side},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    pane_input(renderer, pane, side);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("drag: turn, middle drag: pan, wheel: zoom, double-click: frame again");
    pane_labels(renderer.preview, pane, shown, origin, side);
    pane_toolbar(editor, renderer, pane);
}

static void model_actions(Editor& editor, Renderer& renderer, const Asset& asset) {
    theme::toggle("with collision", &editor.tools.withCollision);
    if (theme::primary_button("Place with mouse"))
        start_place_tool(editor.tools, asset.name);
    ImGui::SameLine();
    ImGui::BeginDisabled(!editor.project.loaded);
    if (ImGui::Button("Place at view centre"))
        place_at_view_centre(editor, renderer, asset.name);
    ImGui::EndDisabled();
    if (ImGui::Button("Add to brush"))
        add_to_brush(editor.tools, asset.name);
    ImGui::SameLine();
    ImGui::BeginDisabled(!editor.project.loaded);
    if (ImGui::Button("Select uses in map"))
        select_uses(editor, asset.name);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!editor.project.loaded || editor.selSet.empty());
    std::string replace = "Replace selected (" + std::to_string(editor.selSet.size()) + ")";
    if (ImGui::Button(replace.c_str()))
        replace_models(editor, renderer, sel_list(editor), asset.name);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Gives every selected mesh this model; place, turn and size stay (one undo step)");
}
static void info_shape(const ModelInfo& info) {
    for (size_t lod = 0; lod < info.lods.size(); lod++)
        ImGui::TextDisabled("LOD %d: %d triangles, %d surfaces%s", (int)lod, info.lods[lod].triangles,
                            (int)info.lods[lod].surfaces.size(), info.done ? "" : " ...");
    if (!info.done)
        return;
    if (info.typeTriangles.empty())
        ImGui::TextDisabled("no collision");
    for (const auto& [type, triangles] : info.typeTriangles) {
        ImVec2 at = ImGui::GetCursorScreenPos();
        float square = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(at, {at.x + square, at.y + square}, surface_colour(type), 2);
        ImGui::Dummy({square, square});
        ImGui::SameLine();
        ImGui::TextDisabled("%s: %d collision triangles", type.c_str(), triangles);
    }
}
static void info_materials(Editor& editor, UiState& ui, const ModelInfo& info, const Asset& asset) {
    std::string materials = "Materials (" + std::to_string(info.materials.size()) + ")###materials";
    if (ImGui::TreeNode(materials.c_str())) {
        for (const std::string& material : info.materials)
            if (ImGui::Selectable(material.c_str()))
                browser_find(ui.browser, A_MATERIAL, material);
        ImGui::TreePop();
    }
    uint64_t total = 0;
    for (const std::string& name : asset.textures)
        if (const Asset* texture = find_asset(editor.assets, A_TEXTURE, name))
            total += texture_memory(texture->width, texture->height, texture->format);
    std::string textures =
        "Textures (" + std::to_string(asset.textures.size()) + ", " + memory_text(total) + ")###textures";
    if (!ImGui::TreeNode(textures.c_str()))
        return;
    for (const std::string& name : asset.textures) {
        const Asset* texture = find_asset(editor.assets, A_TEXTURE, name);
        if (ImGui::Selectable(name.c_str()))
            browser_find(ui.browser, A_TEXTURE, name);
        if (texture)
            ImGui::TextDisabled("    %d x %d %s, %s", texture->width, texture->height, texture->format.c_str(),
                                memory_text(texture_memory(texture->width, texture->height, texture->format)).c_str());
        else
            ImGui::TextDisabled("    not in the game files");
    }
    ImGui::TreePop();
}
static void info_maps(const Editor& editor, const Asset& asset) {
    const MapUseIndex& uses = editor.mapUses;
    if (!uses.ready()) {
        ImGui::TextDisabled("finding the maps that place it: %d of %d", uses.maps_read(), uses.map_count());
        return;
    }
    std::vector<std::string> maps = uses.maps_placing(asset.name);
    if (maps.empty()) {
        ImGui::TextDisabled("not placed in a shipped map");
        return;
    }
    std::string label = "Placed in " + std::to_string(maps.size()) + " shipped maps###maps";
    if (ImGui::TreeNode(label.c_str())) {
        for (const std::string& map : maps)
            ImGui::TextDisabled("%s", map.c_str());
        ImGui::TreePop();
    }
}
void model_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    model_actions(editor, renderer, asset);
    ModelInfo& info = ui.browser.models.info;
    if (info.name != asset.name)
        return;  // the pane starts reading it
    theme::section_header("Information");
    info_shape(info);
    info_materials(editor, ui, info, asset);
    info_maps(editor, asset);
}
void model_menu(Editor& editor, Renderer& renderer, BrowserUi&, const Asset& asset) {
    if (ImGui::MenuItem("Place with mouse"))
        start_place_tool(editor.tools, asset.name);
    if (ImGui::MenuItem("Place at view centre", nullptr, false, editor.project.loaded))
        place_at_view_centre(editor, renderer, asset.name);
    if (ImGui::MenuItem("Add to brush"))
        add_to_brush(editor.tools, asset.name);
    if (ImGui::MenuItem("Select uses in map", nullptr, false, editor.project.loaded))
        select_uses(editor, asset.name);
    std::string replace = "Replace selected (" + std::to_string(editor.selSet.size()) + ")";
    if (ImGui::MenuItem(replace.c_str(), nullptr, false, editor.project.loaded && !editor.selSet.empty()))
        replace_models(editor, renderer, sel_list(editor), asset.name);
}
