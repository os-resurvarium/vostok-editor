#pragma once
#include "browser/model_preview.h"
#include "browser/orbit.h"
#include "project/selection.h"

struct BrowserUi;

// hidden: the emitters switched off; usesFor: the effect and map revision uses was found for.
struct ParticlePane {
    Orbit orbit;
    bool playing = true, loop = true, bounds = false, grid = true;
    float speed = 1;
    PreviewBackground background = PB_GREY;
    std::vector<char> hidden;
    std::string framedFor;
    std::vector<Sel> uses;
    std::string usesFor;
    bool weaponsRead = false;
    std::map<std::string, std::vector<std::string>> weapons;
};

void particle_pane_follow(Editor& editor, Renderer& renderer, ParticlePane& pane, const Asset& asset);
void particle_activate(Editor& editor, Renderer& renderer, const Asset& asset);
void particle_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
void particle_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void particle_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
ID3D11ShaderResourceView* particle_live_picture(Renderer& renderer, const Asset& asset);
