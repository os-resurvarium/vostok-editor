// Error toasts: every failure sent through report_error (core/log.h) shows here, above the status bar's right end.
#include "ui/ui.h"
#include "core/log.h"
#include <imgui_internal.h>  // BringWindowToDisplayFront

// A toast stays this long unless the mouse is on it; at most this many are kept (the oldest go first).
static constexpr double kToastSeconds = 12;
static constexpr size_t kMostToasts = 4;
// Text width in font sizes, gap to the window's edges in pixels at 100 %.
static constexpr float kToastLetters = 26;
static constexpr float kToastMargin = 12;

static void take_errors(Log& log, std::vector<Toast>& toasts) {
    std::vector<std::string> errors;
    {
        std::lock_guard<std::mutex> lock(log.mutex);
        errors.swap(log.errors);
    }
    for (std::string& error : errors)
        toasts.push_back({std::move(error), ImGui::GetTime()});
    if (toasts.size() > kMostToasts)
        toasts.erase(toasts.begin(), toasts.end() - kMostToasts);
}

void ui_toasts(Log& log, UiState& ui) {
    take_errors(log, ui.toasts);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    float margin = theme::px(kToastMargin);
    float width = std::min(ImGui::GetFontSize() * kToastLetters, viewport->WorkSize.x - 2 * margin);
    float bottom = viewport->WorkPos.y + viewport->WorkSize.y - margin;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    // Newest at the bottom; each one is a small window of its own, so it is drawn above the panels.
    for (int index = (int)ui.toasts.size() - 1; index >= 0; index--) {
        Toast& toast = ui.toasts[index];
        ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x - margin, bottom}, ImGuiCond_Always,
                                {1, 1});
        ImGui::SetNextWindowSizeConstraints({width, 0}, {width, FLT_MAX});
        ImGui::PushStyleColor(ImGuiCol_Border, theme::vec(theme::ERROR_TEXT));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
        bool close = false;
        std::string name = "##toast" + std::to_string(index);
        if (ImGui::Begin(name.c_str(), nullptr, flags)) {
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
            ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
            ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s  %s", ICON_LC_CIRCLE_X, toast.text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
            close = ImGui::SmallButton(ICON_LC_X);
            ImGui::SetItemTooltip("Dismiss (the log keeps the message)");
            if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
                toast.since = ImGui::GetTime();  // read first: it stays while the mouse is on it
            bottom -= ImGui::GetWindowHeight() + theme::px(kToastMargin) / 2;
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (close || ImGui::GetTime() - toast.since > kToastSeconds)
            ui.toasts.erase(ui.toasts.begin() + index);
    }
}
