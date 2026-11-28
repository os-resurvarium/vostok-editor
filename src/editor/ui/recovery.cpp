#include "ui/recovery.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/workspace.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

// The path is <data>\autosave\<map>\<file>.
static fs::path data_of(const AutosaveEntry& entry) {
    return entry.file.parent_path().parent_path().parent_path();
}
// Lists the autosaves newer than their map's saved copy; shows the window when there is one.
void offer_recovery(Editor&, UiState& ui, const std::vector<fs::path>& crashedData) {
    ui.recovery.entries.clear();
    for (const fs::path& data : crashedData)
        for (const AutosaveEntry& entry : list_autosaves(data / "overlay"))
            if (entry.newerThanSave)
                ui.recovery.entries.push_back(entry);
    std::sort(ui.recovery.entries.begin(), ui.recovery.entries.end(),
              [](const AutosaveEntry& first, const AutosaveEntry& second) { return first.time > second.time; });
    ui.recovery.afterCrash = true;
    ui.recovery.shown = !ui.recovery.entries.empty();
    ui.recovery.confirmDiscard = -1;
}
void open_recovery(Editor& editor, UiState& ui, bool afterCrash) {
    ui.recovery.entries = list_autosaves(editor.settings.overlay);
    ui.recovery.afterCrash = afterCrash;
    show_window(ui.recovery.shown, kRecoveryTitle);
    ui.recovery.confirmDiscard = -1;
}
// The open one, else the first whose data folder holds it (-1: none).
static int workspace_of(Editor& editor, const AutosaveEntry& entry) {
    std::error_code error;
    fs::path data = data_of(entry);
    Settings& settings = editor.settings;
    if (settings.wsOpen >= 0 && fs::equivalent(ws_data(settings, settings.workspaces[settings.wsOpen]), data, error))
        return settings.wsOpen;
    for (int index = 0; index < (int)settings.workspaces.size(); index++)
        if (fs::equivalent(ws_data(settings, settings.workspaces[index]), data, error))
            return index;
    return -1;
}
// One command, unsaved. False, with the reason in the status line, when that fails.
bool recover_entry(Editor& editor, Renderer& renderer, UiState& ui, const AutosaveEntry& entry) {
    int workspace = workspace_of(editor, entry);
    if (workspace < 0) {
        editor.log.status = "no game folder keeps its data in " + data_of(entry).u8string();
        return false;
    }
    if (workspace != editor.settings.wsOpen && !open_workspace(editor, renderer, ui, workspace))
        return false;
    ui.showOpen = false;
    return recover_autosave(editor, renderer, entry);
}
static std::string time_text(int64_t seconds) {
    time_t time = (time_t)seconds;
    tm local{};
    localtime_s(&local, &time);
    char text[40];
    strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", &local);
    return text;
}
// Discard needs a second click. True when the list changed (recovered or discarded).
static bool recovery_row(Editor& editor, Renderer& renderer, UiState& ui, int index) {
    const AutosaveEntry& entry = ui.recovery.entries[index];
    ImGui::PushID(index);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.map.c_str());
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(time_text(entry.time).c_str());
    ImGui::TableNextColumn();
    ImGui::TextDisabled(entry.newerThanSave ? "newer than the saved map" : "older than the saved map");
    ImGui::TableNextColumn();
    bool changed = false;
    if (ImGui::SmallButton("Recover") && recover_entry(editor, renderer, ui, entry)) {
        ui.recovery.shown = false;
        changed = true;
    }
    ImGui::SameLine();
    bool confirming = ui.recovery.confirmDiscard == index;
    if (ImGui::SmallButton(confirming ? "Delete it" : "Discard")) {
        if (confirming && discard_autosave(entry)) {
            ui.recovery.entries.erase(ui.recovery.entries.begin() + index);
            ui.recovery.confirmDiscard = -1;
            changed = true;
        } else
            ui.recovery.confirmDiscard = index;
    }
    ImGui::PopID();
    return changed;
}
void ui_recovery(Editor& editor, Renderer& renderer, UiState& ui) {
    RecoveryUi& recovery = ui.recovery;
    if (!recovery.shown)
        return;
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x / 2, viewport->WorkPos.y + 80},
                            ImGuiCond_Appearing, {0.5f, 0});
    ImGui::SetNextWindowSize(
        {std::min(viewport->WorkSize.x - 40, 54 * ImGui::GetFontSize()), 20 * ImGui::GetFontSize()},
        ImGuiCond_Appearing);  // in letters: fits the font
    if (ImGui::Begin(kRecoveryTitle, &recovery.shown, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetWindowFocus();  // in front of the panels
        ImGui::TextWrapped(recovery.afterCrash
                               ? "The editor did not close normally last time. These autosaves hold changes that were "
                                 "not saved:"
                               : "The autosaves of this game folder, newest first:");
        if (editor.project.loaded && editor.project.dirty) {
            theme::hazard_bar();
            theme::warning("Recovering opens its map: the unsaved changes of %s are dropped.",
                           editor.project.name.c_str());
        }
        if (recovery.entries.empty())
            ImGui::TextDisabled("no autosaves");
        if (ImGui::BeginTable("autosaves", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              {0, -ImGui::GetFrameHeightWithSpacing()})) {
            // As wide as their longest text, so they fit any font and size.
            float buttons = ImGui::CalcTextSize("Recover").x + ImGui::CalcTextSize("Delete it").x +
                            4 * ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x;
            ImGui::TableSetupColumn("MAP", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("AUTOSAVED", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::CalcTextSize("0000-00-00 00:00:00").x);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed,
                                    ImGui::CalcTextSize("older than the saved map").x);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, buttons);
            theme::table_headers();
            for (int index = 0; index < (int)recovery.entries.size(); index++)
                if (recovery_row(editor, renderer, ui, index))
                    break;
            ImGui::EndTable();
        }
        if (ImGui::Button("Keep for later"))
            recovery.shown = false;
        ImGui::SameLine();
        ImGui::TextDisabled("(File > Recover autosave lists them again)");
    }
    ImGui::End();
}
