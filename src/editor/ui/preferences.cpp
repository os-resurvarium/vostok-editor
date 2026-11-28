#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/autosave.h"
#include "ui/panel_titles.h"

// The theme is applied again before the next frame: ImGui's style must not change inside a frame.
void set_ui_scale(Settings& settings, UiState& ui, float chosen) {
    settings.uiScale = chosen;
    if (!settings.headless)
        save_settings(settings);
    ui.reloadTheme = true;
}

static void preferences_scale(Settings& settings, UiState& ui) {
    theme::section_header("Interface");
    std::string shown = theme::scale_name(settings.uiScale);
    if (settings.uiScale <= 0)
        shown += " (" + theme::scale_name(ui.theme.scale) + ")";
    ImGui::SetNextItemWidth(theme::px(120));
    if (ImGui::BeginCombo("scale", shown.c_str())) {
        for (float step : theme::kScaleSteps)
            if (ImGui::Selectable(theme::scale_name(step).c_str(), settings.uiScale == step))
                set_ui_scale(settings, ui, step);
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("View > Reset layout sizes the panels for a new scale");
}

// A change is saved to the settings file at once.
void ui_preferences(Editor& editor, UiState& ui) {
    if (!ui.showPreferences)
        return;
    ImGui::SetNextWindowSize({theme::px(420), 0}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kPreferencesTitle, &ui.showPreferences)) {
        Settings& settings = editor.settings;
        preferences_scale(settings, ui);
        theme::section_header("Autosave");
        bool changed = false;
        ImGui::SetNextItemWidth(theme::px(120));
        changed |= ImGui::InputInt("minutes between autosaves (0: off)", &settings.autosaveMinutes);
        ImGui::SetNextItemWidth(theme::px(120));
        changed |= ImGui::InputInt("autosaves kept per map", &settings.autosaveKeep);
        settings.autosaveMinutes = std::clamp(settings.autosaveMinutes, 0, 120);
        settings.autosaveKeep = std::clamp(settings.autosaveKeep, 1, 100);
        if (changed && !settings.headless)
            save_settings(settings);
        ImGui::TextDisabled("into %s", autosave_root(settings.overlay).u8string().c_str());
        if (kDeveloperFeatures) {
            std::lock_guard<std::mutex> lock(editor.autosaver.mutex);
            if (editor.autosaver.bytes)
                ImGui::TextDisabled("last: %.1f MB, %.1f ms in the frame, %.0f ms written on its own thread",
                                    editor.autosaver.bytes / 1048576.0, editor.autosaver.copyMs,
                                    editor.autosaver.writeMs);
        }
        theme::section_header("Bake and play");
        ImGui::BeginDisabled(!settings.playIntroSeen);
        if (ImGui::Button("Explain Bake and play again next time")) {
            settings.playIntroSeen = false;
            if (!settings.headless)
                save_settings(settings);
        }
        ImGui::EndDisabled();
        theme::section_header("Keys");
        if (ImGui::Button("Keyboard shortcuts..."))
            show_window(ui.keys.shown, kKeysTitle);
    }
    ImGui::End();
}
