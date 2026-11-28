// Top-level windows stay reachable: a window the user opens comes up whole, in front and inside the editor's work
// area (below the toolbar, above the status bar), wherever the layout file or an older, larger screen left it.
#include "ui/ui.h"
#include <imgui_internal.h>

// Windows ImGui or the editor place themselves every frame (bars, the dock space, tooltips, menus), docked ones,
// whose dock node places them, and one whose pivot placement waits for its first size (moving it would cancel that).
static bool placed_elsewhere(const ImGuiWindow* window) {
    const ImGuiWindowFlags fixed =
        ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_NoMove;
    return (window->Flags & fixed) || window->DockNode || window->DockNodeAsHost || window->SetWindowPosVal.x != FLT_MAX;
}

// One axis of a rectangle [start, start + length) kept inside [low, high). cut: give up length at the edge it
// crossed (an edge being dragged); else move the whole rectangle back (shrunk only when it cannot fit).
static void keep_span(float& start, float& length, float low, float high, bool cut, bool fixedLength) {
    if (cut) {
        if (start < low) {
            length -= low - start;
            start = low;
        }
        length = std::min(length, high - start);
        return;
    }
    if (!fixedLength)
        length = std::min(length, high - low);
    start = std::max(low, std::min(start, high - length));
}

static void keep_inside(ImGuiWindow* window, ImVec2 low, ImVec2 high) {
    const ImGuiContext& context = *GImGui;
    // An edge or corner dragged past the work area stops there; a moved or restored window moves back in whole.
    bool resizing = context.ActiveIdWindow == window && context.MovingWindow != window && context.ActiveId != 0;
    bool fixedSize = (window->Flags & ImGuiWindowFlags_AlwaysAutoResize) || window->Collapsed;
    ImVec2 position = window->Pos;
    ImVec2 size = window->SizeFull;
    keep_span(position.x, size.x, low.x, high.x, resizing, fixedSize);
    keep_span(position.y, size.y, low.y, high.y, resizing, fixedSize);
    position = ImTrunc(position);
    if (position.x != window->Pos.x || position.y != window->Pos.y)
        ImGui::SetWindowPos(window, position);
    size = ImTrunc(size);
    if (!fixedSize && (size.x != window->SizeFull.x || size.y != window->SizeFull.y))
        ImGui::SetWindowSize(window, size);
}

// Saved windows not made yet in this run start unfolded and inside the work area at their first frame.
static void fix_saved_windows(ImVec2 low, ImVec2 high) {
    ImGuiContext& context = *GImGui;
    for (ImGuiWindowSettings* saved = context.SettingsWindows.begin(); saved;
         saved = context.SettingsWindows.next_chunk(saved)) {
        saved->Collapsed = false;
        if (saved->DockId != 0 || ImGui::FindWindowByID(saved->ID))
            continue;
        float left = saved->Pos.x, top = saved->Pos.y, width = saved->Size.x, height = saved->Size.y;
        keep_span(left, width, low.x, high.x, false, false);
        keep_span(top, height, low.y, high.y, false, false);
        saved->Pos = ImVec2ih((short)left, (short)top);
        saved->Size = ImVec2ih((short)width, (short)height);
    }
}

void keep_windows_reachable() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 low = viewport->WorkPos;
    ImVec2 high{low.x + viewport->WorkSize.x, low.y + viewport->WorkSize.y};
    if (high.x <= low.x || high.y <= low.y)
        return;  // minimised: nothing to keep inside
    // A popup may drop over the bars it opens from (a toolbar button's list): it stays inside the whole window.
    ImVec2 windowLow = viewport->Pos;
    ImVec2 windowHigh{windowLow.x + viewport->Size.x, windowLow.y + viewport->Size.y};
    fix_saved_windows(low, high);
    for (ImGuiWindow* window : GImGui->Windows) {
        if (placed_elsewhere(window))
            continue;
        // A window folded when it was closed opens unfolded; an open one keeps what the user chose.
        if (!window->WasActive && window->Collapsed)
            ImGui::SetWindowCollapsed(window, false);
        bool popup = window->Flags & ImGuiWindowFlags_Popup;
        keep_inside(window, popup ? windowLow : low, popup ? windowHigh : high);
    }
}

void show_window(bool& shown, const char* title) {
    shown = true;
    if (!ImGui::GetCurrentContext())
        return;  // a headless run without the interface
    ImGuiWindow* window = ImGui::FindWindowByName(title);
    if (!window || !window->WasActive)
        return;  // it opens next frame, and an appearing window comes up in front with its tab chosen
    ImGui::SetWindowCollapsed(window, false);
    ImGui::FocusWindow(window);  // in front of the other windows, or its tab chosen in its dock area
    if (window->DockNode)
        unfold_dock_area(window->DockNode);
}
