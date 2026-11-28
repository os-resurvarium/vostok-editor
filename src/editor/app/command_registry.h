// Commands are declared once (ui/command_list.cpp); menus, shortcuts, palette and keybinding editor all read them.
#pragma once
#include "core/common.h"

struct CommandContext {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
};

// The id must stay stable: user bindings are saved under it. Empty enabled: always; empty checked: not a toggle.
struct CommandSpec {
    std::string id, name, group;
    ImGuiKeyChord defaultKey = 0;
    std::function<void(CommandContext&)> run;
    std::function<bool(CommandContext&)> enabled;
    std::function<bool(CommandContext&)> checked;
    bool repeats = false;
    const char* icon = nullptr;
    // Why it cannot run now, when that is not the usual (no game folder, no map, a tool running, no selection).
    const char* whyDisabled = nullptr;
};

// keys[i]: command i's current key (its default or the user's binding; 0: none).
struct CommandRegistry {
    std::vector<CommandSpec> commands;
    std::vector<ImGuiKeyChord> keys;
    std::unordered_map<std::string, int> byId;
};

// A key shared by several commands, or a command key the editor reserves for something else (camera fly keys).
struct KeyConflict {
    ImGuiKeyChord key = 0;
    std::vector<int> commands;
    std::string reserved;
};

int add_command(CommandRegistry& registry, CommandSpec spec);
int find_command(const CommandRegistry& registry, const std::string& id);
bool command_enabled(const CommandRegistry& registry, int index, CommandContext& context);
bool command_checked(const CommandRegistry& registry, int index, CommandContext& context);
bool run_command(const CommandRegistry& registry, int index, CommandContext& context);
std::string chord_text(ImGuiKeyChord chord);
bool parse_chord(const std::string& text, ImGuiKeyChord& chord);
std::string reserved_use(ImGuiKeyChord chord);
std::vector<KeyConflict> find_conflicts(const CommandRegistry& registry);
void apply_bindings(CommandRegistry& registry, const std::map<std::string, std::string>& bindings);
std::map<std::string, std::string> changed_bindings(const CommandRegistry& registry);
std::string cheat_sheet_text(const CommandRegistry& registry);
std::string cheat_sheet_html(const CommandRegistry& registry);
