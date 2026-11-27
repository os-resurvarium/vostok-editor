// Every colour of the interface comes from a token, never from a number in a panel.
#pragma once
#include "core/common.h"
#include "IconsLucide.h"

namespace theme {

// In the order of the theme file's [colour] section.
enum Token {
    BG_WELL,      // inputs, sliders, logs: sunk below the panel
    BG_BASE,      // menu bar, toolbar, status bar, title bars
    BG_PANEL,     // panels and windows
    BG_RAISED,    // buttons, tabs, popups
    BG_HOVER,     // a hovered button or row
    BG_PRESS,     // a pressed button
    LINE_SEAM,    // inner dividers and table rows
    LINE_EDGE,    // borders
    LINE_SHADOW,  // the dark half of the double edge
    TEXT_1,       // text
    TEXT_2,       // labels and secondary text
    TEXT_3,       // hints, counts and paths (never on a hovered or selected row)
    ACCENT,       // the action colour: selection, focus, primary buttons
    ACCENT_HI,    // a hovered primary button
    ACCENT_LO,    // the bottom of a primary button's gradient
    ACCENT_INK,   // text on the accent
    ACCENT_WASH,  // selected rows and tiles
    OK,           // done, saved, used
    WARN,         // warnings (always with an icon or hazard stripes: the accent's hue)
    ERROR_TEXT,   // error text
    ERROR_FILL,   // error fills (a Delete button hovered)
    KIND_MODELS,  // the asset kinds' colours (browser tiles and tabs)
    KIND_PARTICLES,
    KIND_TEXTURES,
    KIND_MATERIALS,
    KIND_SOUNDS,
    KIND_PREFABS,
    TOKEN_COUNT
};

struct Look {
    float grain = 0.05f;  // the grain's opacity on panels and popups (0: off)
    bool brackets = true, hazard = true, shadows = true, chamfer = true, torn = true;
};

// In the order of the theme file's [font] section. The icons are merged into the interface font, so a label can
// hold icons and text.
enum Role {
    FONT_UI,     // the interface
    FONT_BOLD,   // table headers and primary buttons (smaller)
    FONT_HEAD,   // section headers and big titles (uppercase)
    FONT_MONO,   // numbers, paths, the log
    FONT_ICONS,  // the icons (merged into FONT_UI, no font of their own)
    ROLE_COUNT
};
// size: pixels at 100 %; offsetY moves the glyphs down (icons: to sit on the text's middle).
struct FontFile {
    std::string file;
    float size = 14;
    float offsetY = 0;
};

struct Theme {
    ImVec4 colours[TOKEN_COUNT];
    ImGuiStyle style;       // the sizes (its colours are made from the tokens when the theme is applied)
    float menuSpacing = 9;  // the space between a menu's items ([size] menu.spacing; ImGui's item spacing elsewhere)
    FontFile fonts[ROLE_COUNT];
    Look look;
    std::vector<std::pair<ImGuiCol, ImVec4>> imguiColours;
    float scale = 1;  // the interface scale the sizes and fonts were applied at (ui_scale)
    ImFont* loaded[ROLE_COUNT] = {};
    ImTextureID grain = 0;  // the grain tile (made once, kept through reloads)
    bool still = false;     // headless pictures: moving parts (a bar's sweeping band) stand still, so pictures repeat
};

Theme default_theme();
std::vector<std::string> read_theme(Theme& theme, const std::string& text);
std::vector<std::string> load_theme(Theme& theme, const fs::path& path);
void fill_colours(const Theme& theme, ImVec4* colours);
double contrast(ImVec4 text, ImVec4 background);
const char* token_name(Token token);

std::vector<std::string> load_fonts(Theme& theme, const fs::path& fontFolder, float scale);

// Every size of the theme (pixels at 100 %), the fonts and the panels' sizes are multiplied by the interface scale.
// Settings::uiScale picks one of these steps (0: Auto, which follows the screen).
static const float kScaleSteps[] = {0, 1, 1.1f, 1.25f, 1.5f, 1.75f, 2};
float auto_scale(float dpi, int screenHeight);
float ui_scale(float chosen, float dpi, int screenHeight);
std::string scale_name(float chosen);

void setup(Theme& theme, const fs::path& exeDir, const fs::path& settingsDir, float scale, Log& log,
           ID3D11Device* device);
const Theme& current();
float px(float size);
float value_width(float panelWidth);
void push_menu_style();
void pop_menu_style();
ImU32 col(Token token, float alpha = 1);
ImVec4 vec(Token token);
ImFont* font(Role role);

enum ButtonState {
    BUTTON_IDLE,
    BUTTON_WORKING,
    BUTTON_STOP,
    BUTTON_FAILED
};

float icon_button_width();
bool icon_button(const char* id, const char* icon, bool on);
bool task_button(const char* label, ButtonState state, float fraction, bool moving, float width);
void progress_bar(float fraction, ImVec2 size, const char* overlay = nullptr);
bool toggle(const char* label, bool* on);
bool chip(const char* label, bool on, int count = -1);
void section_header(const char* label);
bool primary_button(const char* label);
void item_tooltip(const char* text, const char* key);
void warning(const char* format, ...) IM_FMTARGS(1);
void table_headers();

std::vector<uint32_t> grain_pixels();
ImTextureID make_grain(ID3D11Device* device);
void free_grain(Theme& theme);
void draw_touches();
void hazard_bar();
void torn_edge(ImDrawList* list, float left, float right, float y, ImU32 colour);

}  // namespace theme
