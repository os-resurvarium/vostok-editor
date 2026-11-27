#pragma once
#include "browser/material_preview.h"
#include "browser/orbit.h"
#include "ui/browser_textures.h"

struct BrowserUi;

struct MaterialPane {
    Orbit orbit;
    PreviewOptions options;
    MaterialShape shape = MS_SPHERE;
    std::string framedFor;
    AssetUses uses;
};

void material_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
void material_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void material_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
void material_activate(Editor& editor, Renderer& renderer, const Asset& asset);
void pick_decal_material(BrowserUi& browser, const std::string& current);
std::string decal_material_to_place(Editor& editor, const BrowserUi& browser);
