#include "ui/ui.h"
#include "app/editor.h"
#include "project/editor_groups.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

// Pixels, squared: a right click that turned the camera moved further.
static const float kClickDistanceSquared = 16;

static std::string browser_model(const Editor& editor, const UiState& ui) {
    int selected = ui.browser.selected[A_MODEL];
    const std::vector<Asset>& models = editor.assets.assets[A_MODEL];
    return selected >= 0 && selected < (int)models.size() ? models[selected].name : "";
}
static void open_on_click(Editor& editor, Renderer& renderer) {
    ImGuiIO& io = ImGui::GetIO();
    if (!editor.project.loaded || io.WantCaptureMouse || !ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] > kClickDistanceSquared)
        return;
    XMVECTOR rayOrigin, rayDir;
    ray_from_mouse(renderer, io.MousePos.x, io.MousePos.y, rayOrigin, rayDir);
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, false, true);
    if (hit.inst >= 0) {
        const Inst& clicked = editor.project.inst[hit.inst];
        if (!is_selected(editor, clicked.list, clicked.index))
            select_clicked(editor, {clicked.list, clicked.index}, false);
    }
    ImGui::OpenPopup("viewport menu");
}
void ui_viewport_menu(Editor& editor, Renderer& renderer, UiState& ui) {
    open_on_click(editor, renderer);
    if (!ImGui::BeginPopup("viewport menu"))
        return;
    std::string model = object_model(obj(editor.project, editor.sel.list, editor.sel.index));
    ImGui::TextDisabled("%s", model.empty() ? "no model" : model.c_str());
    if (ImGui::MenuItem("Find in browser", nullptr, false, !model.empty()))
        browser_find(ui.browser, A_MODEL, model);
    if (ImGui::MenuItem("Select uses in map", nullptr, false, !model.empty()))
        select_uses(editor, model);
    std::string replacement = browser_model(editor, ui);
    std::string replaceLabel = "Replace selected with " + (replacement.empty() ? "the browser's model" : replacement);
    if (ImGui::MenuItem(replaceLabel.c_str(), nullptr, false, !replacement.empty() && !editor.selSet.empty()))
        replace_models(editor, renderer, sel_list(editor), replacement);
    prefab_selection_menu(editor, renderer, ui);
    ImGui::EndPopup();
}
