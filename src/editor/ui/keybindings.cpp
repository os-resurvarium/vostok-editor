#include "ui/keybindings.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "browser/asset_index.h"
#include "core/settings.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

// Only the bindings that differ from the defaults are kept in the settings file.
void set_binding(Settings& settings, CommandRegistry& registry, int index, ImGuiKeyChord chord) {
    registry.keys[index] = chord;
    settings.keyBindings = changed_bindings(registry);
    if (!settings.headless)
        save_settings(settings);
}
// index -1: every command.
void reset_bindings(Settings& settings, CommandRegistry& registry, int index) {
    for (int command = 0; command < (int)registry.commands.size(); command++)
        if (index < 0 || command == index)
            registry.keys[command] = registry.commands[command].defaultKey;
    settings.keyBindings = changed_bindings(registry);
    if (!settings.headless)
        save_settings(settings);
}
// Writes VostokEditor_shortcuts.txt and .html next to the settings file; returns the folder.
std::string export_cheat_sheet(const Settings& settings, const CommandRegistry& registry) {
    fs::path base = settings.settingsDir / "VostokEditor_shortcuts";
    for (const auto& [suffix, text] : {std::make_pair(std::string(".txt"), cheat_sheet_text(registry)),
                                       std::make_pair(std::string(".html"), cheat_sheet_html(registry))}) {
        fs::path file = base;
        file += suffix;
        std::ofstream out(file, std::ios::binary);
        out.write(text.data(), (std::streamsize)text.size());
    }
    return base.u8string() + ".txt / .html";
}

static std::map<int, std::string> conflict_texts(const CommandRegistry& registry) {
    std::map<int, std::string> texts;
    for (const KeyConflict& conflict : find_conflicts(registry))
        for (int command : conflict.commands) {
            std::string text;
            for (int other : conflict.commands)
                if (other != command)
                    text += (text.empty() ? "" : ", ") + registry.commands[other].group + ": " +
                            registry.commands[other].name;
            if (!conflict.reserved.empty())
                text += (text.empty() ? "" : ", ") + conflict.reserved;
            texts[command] = "also " + text;
        }
    return texts;
}
// Modifier keys alone do not end the capture.
static void capture_key(Editor& editor, UiState& ui) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ui.keys.capturing = -1;
        return;
    }
    static const ImGuiKey kModifierKeys[] = {ImGuiKey_LeftCtrl,  ImGuiKey_LeftShift,  ImGuiKey_LeftAlt,
                                             ImGuiKey_LeftSuper, ImGuiKey_RightCtrl,  ImGuiKey_RightShift,
                                             ImGuiKey_RightAlt,  ImGuiKey_RightSuper, ImGuiKey_ReservedForModCtrl};
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; key++) {
        if (std::find(std::begin(kModifierKeys), std::end(kModifierKeys), (ImGuiKey)key) != std::end(kModifierKeys) ||
            !ImGui::IsKeyPressed((ImGuiKey)key, false))
            continue;
        set_binding(editor.settings, ui.commands, ui.keys.capturing, ImGui::GetIO().KeyMods | key);
        ui.keys.capturing = -1;
        return;
    }
}
static void binding_row(Editor& editor, UiState& ui, int index, const std::map<int, std::string>& conflicts) {
    CommandRegistry& registry = ui.commands;
    const CommandSpec& spec = registry.commands[index];
    ImGui::PushID(index);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s:", spec.group.c_str());
    ImGui::SameLine();
    ImGui::TextUnformatted(spec.name.c_str());
    ImGui::TableNextColumn();
    auto conflict = conflicts.find(index);
    std::string key = ui.keys.capturing == index ? "press a key (Esc: cancel)" : chord_text(registry.keys[index]);
    if (conflict != conflicts.end())
        ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::ERROR_TEXT));
    if (ImGui::Button((key.empty() ? "(none)" : key).c_str(), {-1, 0}))
        ui.keys.capturing = index;
    if (conflict != conflicts.end()) {
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", conflict->second.c_str());
    }
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", chord_text(spec.defaultKey).c_str());
    ImGui::TableNextColumn();
    if (ImGui::SmallButton("Clear"))
        set_binding(editor.settings, registry, index, 0);
    ImGui::SameLine();
    ImGui::BeginDisabled(registry.keys[index] == spec.defaultKey);
    if (ImGui::SmallButton("Reset"))
        reset_bindings(editor.settings, registry, index);
    ImGui::EndDisabled();
    ImGui::PopID();
}
void ui_keybindings(Editor& editor, Renderer&, UiState& ui) {
    if (!ui.keys.shown)
        return;
    ImGui::SetNextWindowSize({theme::px(640), theme::px(560)}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kKeysTitle, &ui.keys.shown)) {
        if (ui.keys.capturing >= 0)
            capture_key(editor, ui);
        std::map<int, std::string> conflicts = conflict_texts(ui.commands);
        ImGui::SetNextItemWidth(theme::px(260));
        ImGui::InputTextWithHint("##filter", "filter commands", &ui.keys.filter);
        ImGui::SameLine();
        if (ImGui::Button("Reset all"))
            reset_bindings(editor.settings, ui.commands, -1);
        if (conflicts.empty())
            ImGui::TextDisabled("no key is used twice");
        else
            ImGui::TextColored(theme::vec(theme::ERROR_TEXT),
                               "%d commands share a key with another use (red; hover for which)",
                               (int)conflicts.size());
        if (ImGui::BeginTable("bindings", 4,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            // As wide as their longest text, so they fit any font and size.
            const ImGuiStyle& style = ImGui::GetStyle();
            float key = ImGui::CalcTextSize("Ctrl+Shift+Alt+F12").x + 2 * style.FramePadding.x;
            float buttons = ImGui::CalcTextSize("Clear").x + ImGui::CalcTextSize("Reset").x + 4 * style.FramePadding.x +
                            style.ItemSpacing.x;
            ImGui::TableSetupColumn("COMMAND", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("KEY", ImGuiTableColumnFlags_WidthFixed, key);
            ImGui::TableSetupColumn("DEFAULT", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Ctrl+Shift+C").x);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, buttons);
            theme::table_headers();
            std::string filter = lower_text(ui.keys.filter);
            for (int index = 0; index < (int)ui.commands.commands.size(); index++) {
                const CommandSpec& spec = ui.commands.commands[index];
                if (filter.empty() || lower_text(spec.group + ": " + spec.name).find(filter) != std::string::npos)
                    binding_row(editor, ui, index, conflicts);
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
    if (!ui.keys.shown)
        ui.keys.capturing = -1;
}

void ui_cheat_sheet(Editor& editor, UiState& ui) {
    if (!ui.keys.cheatSheet)
        return;
    ImGui::SetNextWindowSize({theme::px(620), theme::px(600)}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kCheatSheetTitle, &ui.keys.cheatSheet)) {
        if (ImGui::Button("Export as text and HTML"))
            ui.keys.exported = export_cheat_sheet(editor.settings, ui.commands);
        if (!ui.keys.exported.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("written: %s", ui.keys.exported.c_str());
        }
        ImGui::Separator();
        std::string text = cheat_sheet_text(ui.commands);
        ImGui::BeginChild("sheet");
        ImGui::TextUnformatted(text.c_str() + text.find('\n') + 1);
        ImGui::EndChild();
    }
    ImGui::End();
}
