// No ImGui context needed: key names come from ImGui's static table.
#include "app/command_registry.h"

// In the order chord text shows them.
struct ModifierName {
    ImGuiKeyChord bit;
    const char* name;
};
static const ModifierName kModifiers[] = {
    {ImGuiMod_Ctrl, "Ctrl"}, {ImGuiMod_Shift, "Shift"}, {ImGuiMod_Alt, "Alt"}, {ImGuiMod_Super, "Super"}};
// Read directly by tools/viewport.cpp while no Ctrl is held.
static const ImGuiKey kFlyKeys[] = {ImGuiKey_W, ImGuiKey_A, ImGuiKey_S, ImGuiKey_D, ImGuiKey_Q, ImGuiKey_E};

int add_command(CommandRegistry& registry, CommandSpec spec) {
    int index = (int)registry.commands.size();
    registry.byId[spec.id] = index;
    registry.keys.push_back(spec.defaultKey);
    registry.commands.push_back(std::move(spec));
    return index;
}
int find_command(const CommandRegistry& registry, const std::string& id) {
    auto found = registry.byId.find(id);
    return found == registry.byId.end() ? -1 : found->second;
}
bool command_enabled(const CommandRegistry& registry, int index, CommandContext& context) {
    const CommandSpec& spec = registry.commands[index];
    return !spec.enabled || spec.enabled(context);
}
bool command_checked(const CommandRegistry& registry, int index, CommandContext& context) {
    const CommandSpec& spec = registry.commands[index];
    return spec.checked && spec.checked(context);
}
bool run_command(const CommandRegistry& registry, int index, CommandContext& context) {
    if (index < 0 || !command_enabled(registry, index, context))
        return false;
    registry.commands[index].run(context);
    return true;
}

std::string chord_text(ImGuiKeyChord chord) {
    ImGuiKey key = (ImGuiKey)(chord & ~ImGuiMod_Mask_);
    if (key == ImGuiKey_None)
        return "";
    std::string text;
    for (const ModifierName& modifier : kModifiers)
        if (chord & modifier.bit)
            text += std::string(modifier.name) + "+";
    return text + ImGui::GetKeyName(key);
}
bool parse_chord(const std::string& text, ImGuiKeyChord& chord) {
    if (text.empty() || _stricmp(text.c_str(), "none") == 0) {
        chord = 0;
        return true;
    }
    ImGuiKeyChord modifiers = 0;
    size_t start = 0;
    for (size_t plus = text.find('+'); plus != std::string::npos; start = plus + 1, plus = text.find('+', start)) {
        std::string part = text.substr(start, plus - start);
        auto modifier = std::find_if(std::begin(kModifiers), std::end(kModifiers), [&](const ModifierName& known) {
            return _stricmp(known.name, part.c_str()) == 0;
        });
        if (modifier == std::end(kModifiers))
            return false;
        modifiers |= modifier->bit;
    }
    std::string keyName = text.substr(start);
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_ReservedForModCtrl; key++)
        if (_stricmp(ImGui::GetKeyName((ImGuiKey)key), keyName.c_str()) == 0) {
            chord = modifiers | key;
            return true;
        }
    return false;
}
std::string reserved_use(ImGuiKeyChord chord) {
    ImGuiKey key = (ImGuiKey)(chord & ~ImGuiMod_Mask_);
    bool flyModifiers = (chord & ImGuiMod_Mask_ & ~ImGuiMod_Shift) == 0;
    bool flyKey = std::find(std::begin(kFlyKeys), std::end(kFlyKeys), key) != std::end(kFlyKeys);
    return flyModifiers && flyKey ? "camera fly (W A S D Q E; Shift: faster)" : "";
}
std::vector<KeyConflict> find_conflicts(const CommandRegistry& registry) {
    std::map<ImGuiKeyChord, std::vector<int>> byKey;
    for (int index = 0; index < (int)registry.keys.size(); index++)
        if (registry.keys[index])
            byKey[registry.keys[index]].push_back(index);
    std::vector<KeyConflict> conflicts;
    for (auto& [key, commands] : byKey) {
        std::string reserved = reserved_use(key);
        if (commands.size() > 1 || !reserved.empty())
            conflicts.push_back({key, commands, reserved});
    }
    return conflicts;
}

void apply_bindings(CommandRegistry& registry, const std::map<std::string, std::string>& bindings) {
    for (int index = 0; index < (int)registry.commands.size(); index++) {
        registry.keys[index] = registry.commands[index].defaultKey;
        auto found = bindings.find(registry.commands[index].id);
        ImGuiKeyChord chord = 0;
        if (found != bindings.end() && parse_chord(found->second, chord))
            registry.keys[index] = chord;
    }
}
std::map<std::string, std::string> changed_bindings(const CommandRegistry& registry) {
    std::map<std::string, std::string> bindings;
    for (int index = 0; index < (int)registry.commands.size(); index++)
        if (registry.keys[index] != registry.commands[index].defaultKey)
            bindings[registry.commands[index].id] = registry.keys[index] ? chord_text(registry.keys[index]) : "none";
    return bindings;
}

static std::vector<std::pair<std::string, std::vector<int>>> bound_by_group(const CommandRegistry& registry) {
    std::vector<std::pair<std::string, std::vector<int>>> groups;
    for (int index = 0; index < (int)registry.commands.size(); index++) {
        if (!registry.keys[index])
            continue;
        const std::string& group = registry.commands[index].group;
        auto found =
            std::find_if(groups.begin(), groups.end(), [&](const auto& entry) { return entry.first == group; });
        if (found == groups.end())
            found = groups.insert(groups.end(), {group, {}});
        found->second.push_back(index);
    }
    return groups;
}
std::string cheat_sheet_text(const CommandRegistry& registry) {
    std::string text = "Vostok Editor: keyboard shortcuts\n";
    for (const auto& [group, commands] : bound_by_group(registry)) {
        text += "\n" + group + "\n";
        for (int index : commands) {
            std::string key = chord_text(registry.keys[index]);
            text += "  " + key + std::string(key.size() < 18 ? 18 - key.size() : 1, ' ') +
                    registry.commands[index].name + "\n";
        }
    }
    return text;
}
static std::string html_escaped(const std::string& text) {
    std::string escaped;
    for (char letter : text) {
        if (letter == '&')
            escaped += "&amp;";
        else if (letter == '<')
            escaped += "&lt;";
        else if (letter == '>')
            escaped += "&gt;";
        else
            escaped += letter;
    }
    return escaped;
}
std::string cheat_sheet_html(const CommandRegistry& registry) {
    std::string html = "<!doctype html>\n<html><head><meta charset=\"utf-8\"><title>Vostok Editor shortcuts</title>\n"
                       "<style>body{font:13px sans-serif;columns:2;margin:24px}h1{column-span:all;font-size:18px}"
                       "table{break-inside:avoid;margin-bottom:12px;border-collapse:collapse}th{text-align:left}"
                       "td{padding:1px 8px 1px 0}kbd{font:12px monospace;border:1px solid #999;border-radius:3px;"
                       "padding:0 3px}</style></head><body>\n<h1>Vostok Editor: keyboard shortcuts</h1>\n";
    for (const auto& [group, commands] : bound_by_group(registry)) {
        html += "<table><tr><th colspan=\"2\">" + html_escaped(group) + "</th></tr>\n";
        for (int index : commands)
            html += "<tr><td><kbd>" + html_escaped(chord_text(registry.keys[index])) + "</kbd></td><td>" +
                    html_escaped(registry.commands[index].name) + "</td></tr>\n";
        html += "</table>\n";
    }
    return html + "</body></html>\n";
}
