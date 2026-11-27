#include "ui/ui.h"
#include "ui/panel_titles.h"
#include "core/log.h"

void ui_log(Log& log, UiState& ui) {
    if (ui.showLog) {
        ImGui::SetNextWindowSize({theme::px(700), theme::px(300)}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(kLogTitle, &ui.showLog)) {
            std::lock_guard<std::mutex> lock(log.mutex);
            ImGui::TextUnformatted(log.text.c_str());
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 5)
                ImGui::SetScrollHereY(1.0f);
        }
        ImGui::End();
    }
}
