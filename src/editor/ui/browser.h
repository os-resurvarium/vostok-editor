#pragma once
#include "browser/asset_index.h"
#include "browser/search.h"
#include "ui/theme.h"
#include "ui/browser_materials.h"
#include "ui/browser_models.h"
#include "ui/browser_particles.h"
#include "ui/browser_prefabs.h"
#include "ui/browser_sounds.h"
#include "ui/browser_textures.h"

// Pixels at 100 %: the tiles are drawn at the interface scale.
static const int kListTileSize = 40;
static const int kMaxTileSize = 256;
static const int kStartTileSize = 96;

enum BrowserSource {
    SRC_ALL,
    SRC_FAVORITES,
    SRC_RECENT,
    SRC_USED,
    SRC_COLLECTION,
    SRC_SHELF,
    SRC_FOLDER
};

struct BrowserChip {
    std::string name, query;
};

// tileSize kListTileSize shows a list (sounds start so: no picture); tileTab: the tab tileSize belongs to.
// scrollRequest: the grid's scroll for the next frame (--browser-bench; -1: none).
struct BrowserUi {
    bool shown = false;
    int tab = A_MODEL;
    std::string search;
    std::set<std::string> chips;
    BrowserSource source = SRC_ALL;
    std::string sourceValue;
    int tileSize = kStartTileSize;
    int tileSizes[A_KIND_COUNT] = {kStartTileSize, kStartTileSize, kStartTileSize,
                                   kStartTileSize, kListTileSize,  kStartTileSize};
    int tileTab = A_MODEL;
    int selected[A_KIND_COUNT] = {-1, -1, -1, -1, -1, -1};
    std::vector<int> rows;
    std::string rowsFor, searchError;
    std::vector<int> uses[A_KIND_COUNT];
    std::string usesFor;
    double usesMs = 0;
    std::string newCollection, newTag, newChip;
    bool scrollToSelected = false, tabsReady = false;
    int columns = 1;
    float scrollRequest = -1;
    AssetKind findKind = A_MODEL;
    std::string findName;
    ModelPane models;
    ParticlePane particles;
    TexturePane textures;
    MaterialPane materials;
    SoundPane sounds;
    PrefabUi prefabs;
};

// Null function pointers: none (a null preview shows the thumbnail; a null dragPayload: not dragged).
struct BrowserTab {
    const char* label;
    theme::Token colour;
    std::vector<BrowserChip> chips;
    void (*activate)(Editor& editor, Renderer& renderer, const Asset& asset);
    void (*preview)(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
    void (*details)(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
    void (*menu)(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
    const char* dragPayload;
    ID3D11ShaderResourceView* (*livePicture)(Renderer& renderer, const Asset& asset);
    void (*listStrip)(Editor& editor, const Asset& asset, ImVec2 low, ImVec2 high);
};

const BrowserTab& browser_tab(int kind);
void browser_find(BrowserUi& browser, AssetKind kind, const std::string& name);
bool browser_settled(const Editor& editor, const Renderer& renderer, const BrowserUi& browser);
float browser_strip_height();
void ui_browser(Editor& editor, Renderer& renderer, UiState& ui);
