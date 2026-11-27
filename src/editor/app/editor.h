#pragma once
#include "core/common.h"
#include "app/background_tasks.h"
#include "app/tasks.h"
#include "browser/asset_index.h"
#include "browser/map_uses.h"
#include "browser/prefab_library.h"
#include "browser/user_data.h"
#include "browser/waveforms.h"
#include "core/log.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/sounds.h"
#include "project/autosave.h"
#include "project/import047.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/visibility.h"
#ifndef VOSTOK_RELEASE
#include "project/live_link.h"
#endif
#include "tools/edit_tools.h"
#include "tools/terrain_sculpt.h"

struct Editor {
    Settings settings;
    Log log;
    // vfs047: the 0.47 reference game's archives, when one is set.
    Vfs vfs;
    std::unique_ptr<Vfs> vfs047;
    // variants: the weather variants the game can still get.
    std::vector<std::string> projects, variants;
    // envOverrides: --env key=value applied to every map opened (not saved unless the user saves).
    Project project;
    std::vector<std::string> envOverrides;
    // sel: the primary (last clicked) object; selSet: every selected one; selKeys: their sel_key numbers.
    Sel sel;
    std::vector<Sel> selSet;
    std::set<long long> selKeys;
    // view: filters that are never saved (isolation); openGroup: the group entered, its members select one by one.
    ViewFilters view;
    std::string openGroup;
    // placeNoWalker: placed models get no walker collision copy (trees: bullets and players still collide).
    bool syncCollision = true;
    bool placeNoWalker = false;
    std::vector<Import047> imports047;
    bc::Node project047;
    Tasks tasks;
    BackgroundTasks background;
    Jobs jobs;
#ifndef VOSTOK_RELEASE
    LiveLink live;
#endif
    bool playAfterBake = false;
    // lockGround: terrain and background meshes cannot be clicked or box-selected.
    bool listShown[L_COUNT] = {true, false, true, true, false};
    bool lockGround = true;
    bool hideProbes = false;
    EditTools tools;
    Terrain terrain;
    Anomalies anomalies;
    Sounds sounds;
    // The material paths imported models wrote as cutouts (shared materials keep it).
    std::set<std::string> cutoutMaterials;
    AssetIndex assets;
    BrowserUser browserUser;
    MapUseIndex mapUses;
    WaveCache waves;
    // Opened when first needed (project/prefabs.h).
    PrefabLibrary prefabs;
    Autosaver autosaver;
};
