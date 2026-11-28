#pragma once
#include "core/common.h"
#include "app/command_registry.h"
#include "game/model_read.h"
#include "project/bake.h"
#include "project/field_defaults.h"
#include "project/selection.h"
#include "tools/scene_import.h"
#include "ui/browser.h"
#include "ui/command_palette.h"
#include "ui/keybindings.h"
#include "ui/outliner.h"
#include "ui/recovery.h"
#include "ui/theme.h"
#include "ui/toolbar_layout.h"

struct ImGuiDockNode;

// An error toast (ui/toasts.cpp); since: when it appeared, or when the mouse was last on it (ImGui time).
struct Toast {
    std::string text;
    double since = 0;
};

struct Issue {
    Sel at;
    std::string what;
};

// filter: lower case (empty: every field); menu: a field's right-click menu, true when it changed something.
struct FieldOptions {
    std::string filter;
    std::function<bool(const std::vector<bc::Node*>& peers, const std::vector<std::string>& path,
                       const std::string& label)>
        menu;
};

// shipped: the open map as shipped (the values Reset puts back), read when a field's menu first needs it.
struct InspectorUi {
    std::string search;
    ShippedMap shipped;
};

// confirm_unsaved's question, open until answered; doing: what the action does ("open another map").
struct UnsavedPrompt {
    bool open = false, opening = false;
    std::string doing;
    std::function<void()> action;
};

// Group widths as last drawn (pixels; 0: not drawn yet at this scale), measured at scale.
struct ToolbarUi {
    float scale = 0;
    float tools = 0, flySpeed = 0, flyPresets = 0, snapping = 0;
};

struct UiState {
    // ImGui keeps a pointer to layoutIni's text.
    std::string layoutIni;
    ImGuiID dockspace = 0;
    // ImGui's user data points at theme.
    theme::Theme theme;
    bool reloadTheme = false, layoutPending = false;
    // View > Content drawer: open or fold the asset browser at the next frame.
    bool drawerPending = false;
    bool showWorkspaces = false, showOpen = false, showPort = false, showImport = false, showLog = false,
         showDemo = false, showStyleEditor = false, showHistory = false, showAbout = false;
    // Game folders window: the folder whose settings are open, the one whose Remove waits for its second click (-1:
    // none).
    int editWorkspace = -1, removeWorkspace = -1;
    OutlinerUi outliner;
    char projFilter[128] = "";
    bool checkNow = false;
    std::vector<Issue> issues;
    // Model import window.
    bool showImport2 = false;
    std::string impFile, impName, impReport, impLast;
    ImpOptions impOpt;
    int impMat = 0;
    bool showAnom = false;
    std::vector<std::string> fxNames;
    bool showSounds = false;
    char sndFilter[96] = "";
    // Asset import window; the sky arrays hold [0] sky and [1] clouds; assetLast: the last sky, clouds and sound.
    int assetTab = 0;
    std::string texFile, texName, texFilter;
    bool texReplace = false, texFlip = false;
    int texKind = 0, texMax = 2048;
    std::vector<std::string> texList;
    std::string skyFile[2], skyName[2];
    bool skyPanorama[2] = {true, true}, skyMirror[2] = {true, true}, skyReplace = true, skyHideClouds = true;
    float skyStrength[2] = {1.f, 1.f}, skyRotation[2] = {0.f, 0.f};
    std::string sndFile, sndName;
    float sndVolume = 1.f;
    std::string assetLast[3];
    // Scene, Terrain and Vegetation import tabs.
    std::string sceneFile, sceneName;
    SceneOptions sceneOpt;
    int sceneMat = 0;
    std::string terrFile, terrName = "import/ground";
    SceneOptions terrOpt;
    std::string vegFile, vegName = "import/plants";
    SceneOptions vegOpt;
    // Lighting tab: probe cell size in metres.
    float bakeCell = 16, bakeEv = 12;
    int bakeRes = 128;
    bool showGround = false;
    // bakeSetup: the test copy folder setup is shown; bakeRefusal: why the last Bake or Play could not start;
    // showPlayIntro: Bake and play's first-run explanation.
    bool showBake = false, bakeSetup = false, bakeAgree = false;
    BakeRefusal bakeRefusal;
    std::string bakeDir;
    bool showPlayIntro = false, playIntroHide = true;
    // Opens the status bar's task list at the next frame (its button, the tests); ImGui then keeps it open.
    bool openTaskList = false;
    // newKeep: an index into kNewKeep; newPlate: the ground plate's size.
    bool showNew = false, newFront = false;
    std::string newBase, newVariant, newFilter, newReport;
    int newKeep = 2;
    float newPlate = 400;
    BrowserUi browser;
    ToolbarUi toolbar;
    int pickedVariant = 0;
    CommandRegistry commands;
    PaletteUi palette;
    KeysUi keys;
    RecoveryUi recovery;
    bool showPreferences = false;
    InspectorUi inspector;
    // Port window: the 0.47 maps to port; portWeather047: the port takes 0.47's weather instead of the 0.69 map's.
    std::vector<std::string> sources;
    int pickedSource = -1;
    bool portWeather047 = false;
    char saveAs[128] = "";
    std::vector<Toast> toasts;
    UnsavedPrompt unsaved;
};

bool edit_node(Project& project, bc::Node& node, const std::string& label);
bool edit_nodes(Project& project, const std::vector<bc::Node*>& peers, const std::string& label, size_t total = 0,
                const FieldOptions* options = nullptr);
void draw_ui(Editor& editor, Renderer& renderer, UiState& ui);
void ui_transform(Editor& editor, Renderer& renderer);
void ui_inspector(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float displayHeight, float top);
void ui_lighting(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float displayHeight, float top);
void ui_lighting_check(Project& project, Vfs& vfs, Log& log, UiState& ui);
void ui_history(Editor& editor, Renderer& renderer, UiState& ui);
void ui_log(Log& log, UiState& ui);
void ui_menu_bar(Editor& editor, Renderer& renderer, UiState& ui);
void ui_meshes047(Editor& editor, Renderer& renderer, UiState& ui);
void ui_outliner(Editor& editor, Renderer& renderer, UiState& ui, float displayHeight, float top);
void ui_open_project(Editor& editor, Renderer& renderer, UiState& ui);
void ui_port(Editor& editor, Renderer& renderer, UiState& ui);
void ui_shortcuts(Editor& editor, Renderer& renderer, UiState& ui);
void ui_bake(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float top);
void ui_play_intro(Editor& editor, UiState& ui, float displayWidth, float top);
void ui_play_button(CommandContext& context, PlayForm form);
float play_button_width(PlayForm form);
void ui_viewport_menu(Editor& editor, Renderer& renderer, UiState& ui);
void ui_workspaces(Editor& editor, Renderer& renderer, UiState& ui);
void register_editor_commands(CommandRegistry& registry);
void ensure_commands(Editor& editor, UiState& ui);
bool open_map(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name);
void ui_preferences(Editor& editor, UiState& ui);
void set_ui_scale(Settings& settings, UiState& ui, float chosen);
void ui_toolbar(Editor& editor, Renderer& renderer, UiState& ui);
void ui_status_bar(Editor& editor, UiState& ui);
void ui_dock_space(UiState& ui);
void ui_empty_view(const Editor& editor, const UiState& ui);
void unfold_dock_area(ImGuiDockNode* node);
// At the start of every frame: floating windows inside the work area, and a closed window opens unfolded.
void keep_windows_reachable();
// A user action asks for a window: it opens, or comes to the front (its tab chosen, unfolded) when open already.
void show_window(bool& shown, const char* title);
void ui_about(UiState& ui);
void ui_toasts(Log& log, UiState& ui);
// The one flow for every action that replaces or closes the open map (open, New map, switching game folders, quit):
// with unsaved changes it asks Save / Don't save / Cancel first; Cancel, or a Save that fails, drops the action.
void confirm_unsaved(Editor& editor, UiState& ui, const std::string& doing, std::function<void()> action);
void ui_unsaved_prompt(Editor& editor, UiState& ui);
// Opens a map of the open game folder through confirm_unsaved.
void request_open_map(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name);
// The window's close box, Alt+F4 and File > Exit: through confirm_unsaved, then the editor quits.
void request_quit(Editor& editor, UiState& ui);
