// Filter words of the browser's search syntax (t:model, tri<5000, ...) narrow the assets and objects.
#pragma once
#include "core/common.h"
#include "browser/asset_index.h"
#include "project/selection.h"

enum PaletteKind {
    PK_COMMAND,
    PK_SETTING,
    PK_ASSET,
    PK_OBJECT
};

// key: its key in the recent picks (empty: never recorded); disabled: why a command cannot run now (empty: it can).
struct PaletteItem {
    PaletteKind kind = PK_COMMAND;
    std::string label, detail, key, disabled;
    int score = 0;
    int command = -1;
    AssetKind assetKind = A_MODEL;
    int asset = -1;
    Sel object;
};

// focus: the box takes the keyboard focus in the next frame; resultsFor: the text the results were found for.
struct PaletteUi {
    bool open = false, focus = false;
    std::string query, resultsFor;
    std::vector<PaletteItem> results;
    int selected = 0;
    double searchMs = 0;
};

std::vector<PaletteItem> palette_results(Editor& editor, Renderer& renderer, UiState& ui, const std::string& query,
                                         size_t limit);
void palette_pick(Editor& editor, Renderer& renderer, UiState& ui, const PaletteItem& item);
void open_palette(UiState& ui);
void ui_command_palette(Editor& editor, Renderer& renderer, UiState& ui);
