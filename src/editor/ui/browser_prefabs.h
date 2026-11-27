#pragma once
#include "core/common.h"

struct Asset;
struct BrowserUi;

// editing empty: the window saves the selection; else it edits that prefab's metadata. assetsFor: what the
// Prefabs tab's assets were last made from.
struct PrefabUi {
    bool open = false;
    std::string editing;
    std::string name, catalog = "My prefabs", tags, author, description;
    std::string confirmDelete;
    std::string assetsFor;
};

void sync_prefab_assets(Editor& editor, Renderer& renderer, PrefabUi& prefabs);
void count_prefab_uses(const Editor& editor, std::vector<int>& uses);
void prefab_activate(Editor& editor, Renderer& renderer, const Asset& asset);
void prefab_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void prefab_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
void prefab_selection_menu(Editor& editor, Renderer& renderer, UiState& ui);
void ui_prefab_window(Editor& editor, Renderer& renderer, UiState& ui);
