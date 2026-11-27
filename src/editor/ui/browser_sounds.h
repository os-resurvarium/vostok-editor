#pragma once
#include "browser/waveforms.h"
#include "game/sound_falloff.h"
#include "project/selection.h"

struct BrowserUi;

// falloffFor: read once per sound; auditionAt: where the 3D audition was placed, as text; usesFor: the sound, map
// and map revision the uses were found for.
struct SoundPane {
    SoundFalloff falloff;
    std::string falloffFor, auditionAt;
    std::vector<Sel> uses;
    std::string usesFor;
};

void sound_activate(Editor& editor, Renderer& renderer, const Asset& asset);
void sound_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
void sound_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void sound_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
void sound_strip(Editor& editor, const Asset& asset, ImVec2 low, ImVec2 high);
void draw_waveform(ImDrawList* drawList, const std::vector<WavePeak>& peaks, ImVec2 low, ImVec2 high, ImU32 colour);
