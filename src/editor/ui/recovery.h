#pragma once
#include "core/common.h"
#include "project/autosave.h"

// confirmDiscard: the entry whose Discard waits for its second click (-1: none).
struct RecoveryUi {
    bool shown = false, afterCrash = false;
    std::vector<AutosaveEntry> entries;
    int confirmDiscard = -1;
};

void offer_recovery(Editor& editor, UiState& ui, const std::vector<fs::path>& crashedData);
void open_recovery(Editor& editor, UiState& ui, bool afterCrash);
bool recover_entry(Editor& editor, Renderer& renderer, UiState& ui, const AutosaveEntry& entry);
void ui_recovery(Editor& editor, Renderer& renderer, UiState& ui);
