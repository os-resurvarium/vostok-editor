#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/autosave.h"
#include "project/pipeline.h"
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

static void advanced_tools(Settings& settings, HWND window) {
    ImGui::TextUnformatted("Tools folder");
    float browseWidth = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(-browseWidth - ImGui::GetStyle().ItemSpacing.x);
    bool changed = ImGui::InputTextWithHint("##toolsdir", "found by itself - or the folder that holds the tools folder",
                                            &settings.toolsDir);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##toolsdir") && pick_path(window, settings.toolsDir, true))
        changed = true;
    if (changed && !settings.toolsFromCli) {
        apply_tools_dir(settings);
        save_settings(settings);
    }
    if (tools_ok(settings.root))
        ImGui::TextDisabled("helper tools in use: %s%s", settings.root.u8string().c_str(),
                            !settings.toolsDir.empty() && settings.root != fs::u8path(settings.toolsDir)
                                ? "   (the folder above has no tools: using the one found)"
                                : "");
    else
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT),
                           "No helper tools found: choose the folder that holds the tools "
                           "folder of the editor. Without it Bake does not work.");
}

// Paths most users never change: the Python that runs Bake, the tools folder, where the settings are.
static void preferences_advanced(Settings& settings) {
    if (!ImGui::CollapsingHeader("Advanced"))
        return;
    HWND window = (HWND)ImGui::GetMainViewport()->PlatformHandleRaw;
    ImGui::SetNextItemWidth(theme::px(240));
    if (ImGui::InputTextWithHint("Python command", "automatic", &settings.python) && !settings.headless)
        save_settings(settings);
    std::string python = python_command(settings);
    ImGui::TextDisabled("Bake and Play run: %s", python.empty() ? "no Python found" : python.c_str());
    ImGui::TextDisabled("empty: the editor's own Python, else py -3, else python");
    ImGui::Spacing();
    advanced_tools(settings, window);
    ImGui::TextDisabled("settings: %s", settings.settingsFile.u8string().c_str());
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
        preferences_advanced(settings);
    }
    ImGui::End();
}
