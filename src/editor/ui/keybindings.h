#pragma once
#include "core/common.h"

struct CommandRegistry;

// capturing: the command whose key is being captured (-1: none); exported: the files the last export wrote.
struct KeysUi {
    bool shown = false, cheatSheet = false;
    std::string filter;
    int capturing = -1;
    std::string exported;
};

void set_binding(Settings& settings, CommandRegistry& registry, int index, ImGuiKeyChord chord);
void reset_bindings(Settings& settings, CommandRegistry& registry, int index);
std::string export_cheat_sheet(const Settings& settings, const CommandRegistry& registry);
void ui_keybindings(Editor& editor, Renderer& renderer, UiState& ui);
void ui_cheat_sheet(Editor& editor, UiState& ui);
