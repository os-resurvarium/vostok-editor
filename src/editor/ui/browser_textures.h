#pragma once
#include "browser/asset_uses.h"
#include "browser/texture_view.h"

struct BrowserUi;

// usesFor: the asset, map and map revision the uses were found for.
struct AssetUses {
    std::vector<std::string> materials, models;
    MapUses map;
    std::string usesFor;
};

// viewFor: the texture the view was reset for.
struct TexturePane {
    TextureView view;
    std::string viewFor;
    AssetUses uses;
};

const AssetUses& asset_uses(Editor& editor, AssetUses& uses, const Asset& asset);
void uses_details(Editor& editor, UiState& ui, const AssetUses& uses);
void texture_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
void texture_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void texture_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
