#include "ui/ui.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "project/project.h"

static bool history_row(const History& history, int state, const std::string& name) {
    bool undone = state > history.done;
    if (undone)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushID(state);
    bool clicked = ImGui::Selectable(name.c_str(), state == history.done, ImGuiSelectableFlags_AllowOverlap);
    int steps = state - history.done;
    if (steps != 0)
        ImGui::SetItemTooltip("%s %d command%s", steps < 0 ? "undo" : "redo", abs(steps), abs(steps) == 1 ? "" : "s");
    ImGui::PopID();
    if (undone)
        ImGui::PopStyleColor();
    if (state == history.savedAt) {
        ImGui::SameLine();
        ImGui::TextColored(theme::vec(theme::OK), "saved");
    }
    return clicked;
}
// A click goes back or forward to the state after that command, several steps at once.
void ui_history(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!ui.showHistory)
        return;
    ImGui::SetNextWindowSize({theme::px(280), theme::px(340)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kHistoryTitle, &ui.showHistory)) {
        ImGui::End();
        return;
    }
    History& history = editor.project.history;
    ImGui::TextDisabled("%d done, %d undone%s", history.done, (int)history.commands.size() - history.done,
                        history.savedAt < 0 ? "; the saved state is no longer here" : "");
    int target = -1;
    if (history_row(history, 0, "(start)"))
        target = 0;
    for (int index = 0; index < (int)history.commands.size(); index++)
        if (history_row(history, index + 1, history.commands[index].name))
            target = index + 1;
    ImGui::End();
    if (target >= 0)
        undo_to(editor, renderer, target);
}
