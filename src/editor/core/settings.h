#pragma once
#include "core/common.h"
#include "core/vfs.h"

// A game folder ("workspace"): reference = optional 0.47 game folder for the port tools, install = the test copy
// that Bake writes.
struct Workspace {
    std::string name, game, reference, install, data;
};

struct Settings {
    // root: the folder holding tools/ (repository or package): every helper comes from it, its work/ holds edits and
    // caches. toolsDir names it (settings key `tools`, or --tools: toolsFromCli); empty: the exe's folder or one above.
    fs::path exeDir, root;
    std::string toolsDir;
    bool toolsFromCli = false;
    // overlay: the user's edits, read on top of the game's archives.
    fs::path settingsDir, settingsFile, overlay;
    // A headless run's game folders: --game / --game047, else found at start.
    fs::path game069, game047;
    std::vector<Workspace> workspaces;
    int wsOpen = -1;
    // python: the Python command the user set; empty: found by itself (project/pipeline.h python_command).
    std::string python, lastWs, wsError;
    bool autoOpenLast = false;
    // autosaveMinutes 0: off.
    int autosaveMinutes = 3, autosaveKeep = 5;
    bool playIntroSeen = false;
    bool pivotAtOrigin = false;
    // 1 is 100 %; 0 is Auto (the screen's DPI and size).
    float uiScale = 0;
    // keyBindings: command id -> key text ("none": no key), only those that differ from the defaults;
    // recentProjects: "game folder|map", newest first.
    std::map<std::string, std::string> keyBindings;
    std::vector<std::string> recentProjects, recentPicks;
    // Command-line run: no message boxes.
    bool headless = false;
    // --d3d-debug: the Direct3D debug layer, its messages in d3d_debug.log (never in a release build).
    bool d3dDebug = false;
};

void apply_tools_dir(Settings& settings);
void first_run_defaults(Settings& settings);
bool load_settings(Settings& settings);
void save_settings(const Settings& settings);
bool tools_full(const Settings& settings);
bool tools_ok(const fs::path& folder);
void push_recent(std::vector<std::string>& list, const std::string& entry, size_t keep);
fs::path ws_data(Settings& settings, const Workspace& workspace);
std::vector<std::string> find_steam_games();
std::string game_folder_of(const std::string& picked);
bool has_archives(const fs::path& folder);
bool pick_path(HWND owner, std::string& io, bool folder);
