#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "ui/panel_titles.h"
#include <imgui_internal.h>

// Windows not listed float.
static const char* const kLeftPanels[] = {kOutlinerTitle};
static const char* const kRightPanels[] = {kInspectorTitle, kLightingTitle};
static const char* const kBottomPanels[] = {kBrowserTitle, kLogTitle, kHistoryTitle};
// Pixels at 100 %. Neither side takes more than a quarter of the window, so a small window keeps a usable 3D view;
// ImGui gives the rest to the 3D view.
static constexpr float kLeftWidth = 310;
static constexpr float kRightWidth = 320;
static constexpr float kSideMostShare = 0.25f;
static constexpr float kDrawerShare = 0.5f;

// Call before the dock space is drawn in the frame.
static void build_default_layout(ImGuiID dockspace) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace | ImGuiDockNodeFlags_PassthruCentralNode);
    ImVec2 size = ImGui::GetMainViewport()->WorkSize;
    ImGui::DockBuilderSetNodeSize(dockspace, size);
    float rightWidth = std::min(theme::px(kRightWidth), size.x * kSideMostShare);
    float leftWidth = std::min(theme::px(kLeftWidth), size.x * kSideMostShare);
    float bottomHeight = std::min(browser_strip_height(), size.y * kDrawerShare);
    ImGuiID middle = dockspace;
    ImGuiID right = ImGui::DockBuilderSplitNode(middle, ImGuiDir_Right, rightWidth / size.x, nullptr, &middle);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(middle, ImGuiDir_Down, bottomHeight / size.y, nullptr, &middle);
    ImGuiID left =
        ImGui::DockBuilderSplitNode(middle, ImGuiDir_Left, leftWidth / (size.x - rightWidth), nullptr, &middle);
    for (const char* panel : kLeftPanels)
        ImGui::DockBuilderDockWindow(panel, left);
    for (const char* panel : kRightPanels)
        ImGui::DockBuilderDockWindow(panel, right);
    for (const char* panel : kBottomPanels)
        ImGui::DockBuilderDockWindow(panel, bottom);
    ImGui::DockBuilderFinish(dockspace);
    ImGui::SetWindowFocus(kInspectorTitle);  // its tab in front of Lighting's (when the window exists already)
}

// A dock area in the bottom drawer: its parent splits the dock space top to bottom.
static bool in_drawer(const ImGuiDockNode* node) {
    return node && node->ParentNode && node->ParentNode->SplitAxis == ImGuiAxis_Y;
}
static float drawer_open_height() {
    return ImGui::GetMainViewport()->WorkSize.y * kDrawerShare;
}
// ImGui takes the size as it is (not as a share of the two areas); it applies when the dock space is next drawn.
static void set_drawer_height(ImGuiDockNode* node, float height) {
    node->Size.y = node->SizeRef.y = height;
    node->WantLockSizeOnce = true;
}

// Opens the browser's dock area to kDrawerShare, or folds it to its tab bar. Runs before the dock space is drawn:
// the new height applies this frame.
static void toggle_drawer(UiState& ui) {
    if (!ui.browser.shown) {
        ui.browser.shown = true;  // its window docks this frame; the drawer opens it at the next
        return;
    }
    ui.drawerPending = false;
    ImGuiWindow* window = ImGui::FindWindowByName(kBrowserTitle);
    ImGuiDockNode* node = window ? window->DockNode : nullptr;
    if (window)
        ImGui::SetWindowFocus(kBrowserTitle);  // its tab in front of the log's and the history's
    if (!in_drawer(node))
        return;
    float open = drawer_open_height();
    float folded = ImGui::GetFrameHeight();  // the dock's tab bar
    set_drawer_height(node, node->Size.y >= open - 1 ? folded : open);
}

// A window brought forward in a drawer folded to its tab bar would show only its tab.
void unfold_dock_area(ImGuiDockNode* node) {
    if (in_drawer(node) && node->Size.y < 2 * ImGui::GetFrameHeight())
        set_drawer_height(node, drawer_open_height());
}

// Drawn after the bars: they shrink its area. An empty dock space asks for the default layout, built at the start
// of the next frame.
void ui_dock_space(UiState& ui) {
    if (ui.layoutPending) {
        ui.layoutPending = false;
        build_default_layout(ui.dockspace);
    }
    if (ui.drawerPending)
        toggle_drawer(ui);
    ui.dockspace = ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
    ImGuiDockNode* node = ImGui::DockBuilderGetNode(ui.dockspace);
    if (ImGui::GetFrameCount() == 1 && node && node->IsLeafNode())
        ui.layoutPending = true;
}

// Drawn behind the windows.
void ui_empty_view(const Editor& editor, const UiState& ui) {
    if (editor.project.loaded || editor.settings.wsOpen < 0)
        return;
    ImGuiDockNode* middle = ImGui::DockBuilderGetCentralNode(ui.dockspace);
    if (!middle)
        return;
    static const char* const kTitle = "NO MAP OPEN";
    static const char* const kHint =
        "File > Open map (Ctrl+O), or New map (Ctrl+N)\nthen place objects from the asset browser (Ctrl+Space)";
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    ImVec2 centre{middle->Pos.x + middle->Size.x / 2, middle->Pos.y + middle->Size.y / 2};
    ImFont* head = theme::font(theme::FONT_HEAD);
    ImVec2 titleSize = head->CalcTextSizeA(head->FontSize * 1.5f, FLT_MAX, 0, kTitle);
    ImVec2 hintSize = ImGui::CalcTextSize(kHint);
    float width = std::max(titleSize.x, hintSize.x) + 48;
    float height = titleSize.y + hintSize.y + 40;
    ImVec2 low{centre.x - width / 2, centre.y - height / 2};
    ImVec2 high{low.x + width, low.y + height};
    list->AddRectFilled(low, high, theme::col(theme::BG_PANEL));
    theme::torn_edge(list, low.x, high.x, high.y, theme::col(theme::BG_PANEL));
    list->AddRectFilled(low, {low.x + 12, low.y + 2}, theme::col(theme::ACCENT));
    list->AddRectFilled(low, {low.x + 2, low.y + 12}, theme::col(theme::ACCENT));
    list->AddText(head, head->FontSize * 1.5f, {centre.x - titleSize.x / 2, low.y + 16}, theme::col(theme::TEXT_1),
                  kTitle);
    list->AddText({centre.x - hintSize.x / 2, low.y + 24 + titleSize.y}, theme::col(theme::TEXT_2), kHint);
}
