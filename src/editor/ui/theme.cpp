#include "ui/theme.h"
#include "core/log.h"

namespace theme {

// In Token order.
static const char* const kTokenNames[TOKEN_COUNT] = {
    "bg.well",        "bg.base",     "bg.panel",    "bg.raised",   "bg.hover",       "bg.press",
    "line.seam",      "line.edge",   "line.shadow", "text.1",      "text.2",         "text.3",
    "accent",         "accent.hi",   "accent.lo",   "accent.ink",  "accent.wash",    "ok",
    "warn",           "error",       "error.fill",  "kind.models", "kind.particles", "kind.textures",
    "kind.materials", "kind.sounds", "kind.prefabs"};

// In Role order.
static const char* const kRoleNames[ROLE_COUNT] = {"ui", "bold", "head", "mono", "icons"};

struct SizeKey {
    const char* name;
    float ImGuiStyle::* number;
    ImVec2 ImGuiStyle::* pair;
};
static const SizeKey kSizeKeys[] = {
    {"window.padding", nullptr, &ImGuiStyle::WindowPadding},
    {"frame.padding", nullptr, &ImGuiStyle::FramePadding},
    {"item.spacing", nullptr, &ImGuiStyle::ItemSpacing},
    {"item.inner_spacing", nullptr, &ImGuiStyle::ItemInnerSpacing},
    {"cell.padding", nullptr, &ImGuiStyle::CellPadding},
    {"indent", &ImGuiStyle::IndentSpacing, nullptr},
    {"scrollbar.size", &ImGuiStyle::ScrollbarSize, nullptr},
    {"grab.min", &ImGuiStyle::GrabMinSize, nullptr},
    {"window.rounding", &ImGuiStyle::WindowRounding, nullptr},
    {"child.rounding", &ImGuiStyle::ChildRounding, nullptr},
    {"popup.rounding", &ImGuiStyle::PopupRounding, nullptr},
    {"frame.rounding", &ImGuiStyle::FrameRounding, nullptr},
    {"grab.rounding", &ImGuiStyle::GrabRounding, nullptr},
    {"tab.rounding", &ImGuiStyle::TabRounding, nullptr},
    {"scrollbar.rounding", &ImGuiStyle::ScrollbarRounding, nullptr},
    {"window.border", &ImGuiStyle::WindowBorderSize, nullptr},
    {"frame.border", &ImGuiStyle::FrameBorderSize, nullptr},
    {"popup.border", &ImGuiStyle::PopupBorderSize, nullptr},
    {"tab.border", &ImGuiStyle::TabBorderSize, nullptr},
    {"tabbar.border", &ImGuiStyle::TabBarBorderSize, nullptr},
    {"tabbar.overline", &ImGuiStyle::TabBarOverlineSize, nullptr},
    {"separator_text.border", &ImGuiStyle::SeparatorTextBorderSize, nullptr},
    {"separator_text.padding", nullptr, &ImGuiStyle::SeparatorTextPadding},
    {"docking.separator", &ImGuiStyle::DockingSeparatorSize, nullptr},
    {"disabled.alpha", &ImGuiStyle::DisabledAlpha, nullptr},
};

static ImVec4 hex(unsigned rgb, float alpha = 1) {
    return {((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, alpha};
}

// The website's and launcher's palette.
static void default_colours(ImVec4* colours) {
    static const unsigned kDefaults[TOKEN_COUNT] = {
        0x0b0908, 0x100e0b, 0x1b1813, 0x26211a, 0x332c22, 0x3d3529, 0x2e281f, 0x443b2e, 0x000000,
        0xe9e2d2, 0xb3ab9c, 0x928979, 0xe0a033, 0xf0b755, 0xcf8a1f, 0x1c1305, 0x3b2e18, 0x93b86f,
        0xe0a033, 0xe56b47, 0xd2502c, 0x7fa7d6, 0xe08a4f, 0x93b86f, 0x6fb5a8, 0xb08fd0, 0xd6c27a};
    for (int token = 0; token < TOKEN_COUNT; token++)
        colours[token] = hex(kDefaults[token]);
    colours[LINE_SHADOW].w = 140 / 255.f;  // 55 %: the file's #0000008c
}
// Fields not named keep ImGui's own defaults.
static void default_sizes(ImGuiStyle& style) {
    style.WindowPadding = {10, 10};
    style.FramePadding = {7, 4};
    style.ItemSpacing = {8, 6};
    style.ItemInnerSpacing = {6, 4};
    style.CellPadding = {6, 4};
    style.IndentSpacing = 16;
    style.ScrollbarSize = 10;
    style.GrabMinSize = 10;
    style.WindowRounding = 4;
    style.ChildRounding = 4;
    style.PopupRounding = 4;
    style.FrameRounding = 3;
    style.GrabRounding = 2;
    style.TabRounding = 3;
    style.ScrollbarRounding = 3;
    style.WindowBorderSize = 1;
    style.FrameBorderSize = 1;
    style.PopupBorderSize = 1;
    style.TabBorderSize = 0;
    style.TabBarBorderSize = 1;
    style.TabBarOverlineSize = 2;
    style.SeparatorTextBorderSize = 1;
    style.SeparatorTextPadding = {8, 4};
    style.DockingSeparatorSize = 2;
    style.DisabledAlpha = 0.5f;
    // Not in the theme file: titles start at the left, without the collapse triangle.
    style.WindowTitleAlign = {0, 0.5f};
    style.WindowMenuButtonPosition = ImGuiDir_None;
}

static void default_fonts(FontFile* fonts) {
    fonts[FONT_UI] = {"play/Play-Regular.ttf", 14, 0};
    fonts[FONT_BOLD] = {"play/Play-Bold.ttf", 12, 0};
    fonts[FONT_HEAD] = {"russoone/RussoOne-Regular.ttf", 13, 0};
    fonts[FONT_MONO] = {"ptmono/PTM55FT.ttf", 13, 0};
    fonts[FONT_ICONS] = {"lucide/lucide.ttf", 16, 4};
}

// The same values as themes\rough_dark.ini; a unit test keeps the two equal.
Theme default_theme() {
    Theme theme;
    default_colours(theme.colours);
    default_sizes(theme.style);
    default_fonts(theme.fonts);
    return theme;
}

static std::string trimmed(const std::string& text) {
    size_t begin = text.find_first_not_of(" \t\r");
    size_t end = text.find_last_not_of(" \t\r");
    return begin == std::string::npos ? std::string() : text.substr(begin, end - begin + 1);
}
static bool parse_colour(const std::string& text, ImVec4& colour) {
    if (text.size() != 7 && text.size() != 9)
        return false;
    if (text[0] != '#' || text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        return false;
    unsigned long value = strtoul(text.c_str() + 1, nullptr, 16);
    if (text.size() == 7)
        colour = hex((unsigned)value);
    else
        colour = hex((unsigned)(value >> 8), (value & 255) / 255.f);
    return true;
}
static bool parse_switch(const std::string& text, bool& on) {
    if (text != "on" && text != "off" && text != "1" && text != "0")
        return false;
    on = text == "on" || text == "1";
    return true;
}

static bool read_colour(Theme& theme, const std::string& key, const std::string& value) {
    for (int token = 0; token < TOKEN_COUNT; token++)
        if (key == kTokenNames[token])
            return parse_colour(value, theme.colours[token]);
    return false;
}
static bool read_size(Theme& theme, const std::string& key, const std::string& value) {
    if (key == "menu.spacing")
        return sscanf(value.c_str(), "%f", &theme.menuSpacing) == 1;
    for (const SizeKey& size : kSizeKeys) {
        if (key != size.name)
            continue;
        float first = 0;
        float second = 0;
        int count = sscanf(value.c_str(), "%f %f", &first, &second);
        if (size.number && count == 1)
            theme.style.*size.number = first;
        else if (size.pair && count == 2)
            theme.style.*size.pair = {first, second};
        else
            return false;
        return true;
    }
    return false;
}
// "file size [offsetY]": the file below the fonts folder; offsetY moves its glyphs down.
static bool read_font(Theme& theme, const std::string& key, const std::string& value) {
    for (int role = 0; role < ROLE_COUNT; role++) {
        if (key != kRoleNames[role])
            continue;
        std::istringstream words(value);
        FontFile font;
        if (!(words >> font.file >> font.size) || font.size < 4 || font.size > 96)
            return false;
        words >> font.offsetY;
        theme.fonts[role] = font;
        return true;
    }
    return false;
}
static bool read_look(Theme& theme, const std::string& key, const std::string& value) {
    Look& look = theme.look;
    if (key == "grain")
        return sscanf(value.c_str(), "%f", &look.grain) == 1;
    std::pair<const char*, bool*> switches[] = {{"brackets", &look.brackets},
                                                {"hazard", &look.hazard},
                                                {"shadows", &look.shadows},
                                                {"chamfer", &look.chamfer},
                                                {"torn", &look.torn}};
    for (auto& [name, on] : switches)
        if (key == name)
            return parse_switch(value, *on);
    return false;
}
// An ImGuiCol_ by its name without the prefix (TableRowBgAlt = #e9e2d206).
static bool read_imgui_colour(Theme& theme, const std::string& key, const std::string& value) {
    for (ImGuiCol index = 0; index < ImGuiCol_COUNT; index++) {
        if (key != ImGui::GetStyleColorName(index))
            continue;
        ImVec4 colour;
        if (!parse_colour(value, colour))
            return false;
        theme.imguiColours.push_back({index, colour});
        return true;
    }
    return false;
}

// Sections [colour], [size], [font], [look] and [imgui] of "key = value" lines; ';' starts a comment.
// Keys the text does not name stay as they were. Returns the problems, one line each.
std::vector<std::string> read_theme(Theme& theme, const std::string& text) {
    std::vector<std::string> problems;
    std::string section;
    std::istringstream lines(text);
    std::string line;
    for (int number = 1; std::getline(lines, line); number++) {
        line = trimmed(line.substr(0, line.find(';')));
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        size_t equals = line.find('=');
        std::string key = trimmed(line.substr(0, equals));
        std::string value = equals == std::string::npos ? std::string() : trimmed(line.substr(equals + 1));
        bool known = section == "colour"  ? read_colour(theme, key, value)
                     : section == "size"  ? read_size(theme, key, value)
                     : section == "font"  ? read_font(theme, key, value)
                     : section == "look"  ? read_look(theme, key, value)
                     : section == "imgui" ? read_imgui_colour(theme, key, value)
                                          : false;
        if (!known)
            problems.push_back("line " + std::to_string(number) + ": [" + section + "] " + key + " = " + value +
                               " is not a known key and value");
    }
    return problems;
}
// A missing file is one of the problems.
std::vector<std::string> load_theme(Theme& theme, const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {"cannot be read"};
    std::stringstream text;
    text << file.rdbuf();
    return read_theme(theme, text.str());
}

// The token, or its mix with a second token (amount 0..1), at an opacity that multiplies the token's own.
struct ColourUse {
    ImGuiCol target;
    Token token;
    float alpha;
    Token mixWith;
    float amount;
};
// Colours not listed keep ImGui's dark style.
static const ColourUse kColourUses[] = {
    {ImGuiCol_Text, TEXT_1, 1, TEXT_1, 0},
    {ImGuiCol_TextDisabled, TEXT_3, 1, TEXT_3, 0},
    {ImGuiCol_WindowBg, BG_PANEL, 1, BG_PANEL, 0},
    {ImGuiCol_ChildBg, BG_PANEL, 0, BG_PANEL, 0},  // children show their window's panel
    {ImGuiCol_PopupBg, BG_RAISED, 1, BG_RAISED, 0},
    {ImGuiCol_Border, LINE_EDGE, 1, LINE_EDGE, 0},
    {ImGuiCol_BorderShadow, LINE_SHADOW, 1, LINE_SHADOW, 0},
    {ImGuiCol_FrameBg, BG_WELL, 1, BG_WELL, 0},
    {ImGuiCol_FrameBgHovered, BG_WELL, 1, BG_RAISED, 0.5f},
    {ImGuiCol_FrameBgActive, BG_WELL, 1, BG_RAISED, 0.75f},
    {ImGuiCol_TitleBg, BG_BASE, 1, BG_BASE, 0},
    {ImGuiCol_TitleBgActive, BG_PANEL, 1, BG_PANEL, 0},
    {ImGuiCol_TitleBgCollapsed, BG_BASE, 1, BG_BASE, 0},
    {ImGuiCol_MenuBarBg, BG_BASE, 1, BG_BASE, 0},
    {ImGuiCol_ScrollbarBg, BG_BASE, 1, BG_BASE, 0},
    {ImGuiCol_ScrollbarGrab, LINE_EDGE, 1, LINE_EDGE, 0},
    {ImGuiCol_ScrollbarGrabHovered, LINE_EDGE, 1, TEXT_3, 0.5f},
    {ImGuiCol_ScrollbarGrabActive, TEXT_3, 1, TEXT_3, 0},
    {ImGuiCol_CheckMark, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_SliderGrab, LINE_EDGE, 1, TEXT_3, 0.3f},
    {ImGuiCol_SliderGrabActive, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_Button, BG_RAISED, 1, BG_RAISED, 0},
    {ImGuiCol_ButtonHovered, BG_HOVER, 1, BG_HOVER, 0},
    {ImGuiCol_ButtonActive, BG_PRESS, 1, BG_PRESS, 0},
    {ImGuiCol_Header, ACCENT_WASH, 1, ACCENT_WASH, 0},
    {ImGuiCol_HeaderHovered, BG_HOVER, 1, BG_HOVER, 0},
    {ImGuiCol_HeaderActive, BG_PRESS, 1, BG_PRESS, 0},
    {ImGuiCol_Separator, LINE_SEAM, 1, LINE_SEAM, 0},
    {ImGuiCol_SeparatorHovered, LINE_EDGE, 1, LINE_EDGE, 0},
    {ImGuiCol_SeparatorActive, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_ResizeGrip, LINE_EDGE, 1, LINE_EDGE, 0},
    {ImGuiCol_ResizeGripHovered, TEXT_3, 1, TEXT_3, 0},
    {ImGuiCol_ResizeGripActive, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_TabHovered, BG_HOVER, 1, BG_HOVER, 0},
    {ImGuiCol_Tab, BG_RAISED, 1, BG_RAISED, 0},
    {ImGuiCol_TabSelected, BG_PANEL, 1, BG_PANEL, 0},
    {ImGuiCol_TabSelectedOverline, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_TabDimmed, BG_RAISED, 1, BG_RAISED, 0},
    {ImGuiCol_TabDimmedSelected, BG_PANEL, 1, BG_PANEL, 0},
    {ImGuiCol_TabDimmedSelectedOverline, BG_PANEL, 0, BG_PANEL, 0},  // only the focused panel's tab is marked
    {ImGuiCol_DockingPreview, ACCENT, 0.45f, ACCENT, 0},
    {ImGuiCol_DockingEmptyBg, BG_BASE, 1, BG_BASE, 0},
    {ImGuiCol_PlotLines, TEXT_2, 1, TEXT_2, 0},
    {ImGuiCol_PlotLinesHovered, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_PlotHistogram, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_PlotHistogramHovered, ACCENT_HI, 1, ACCENT_HI, 0},
    {ImGuiCol_TableHeaderBg, BG_RAISED, 1, BG_RAISED, 0},
    {ImGuiCol_TableBorderStrong, LINE_EDGE, 1, LINE_EDGE, 0},
    {ImGuiCol_TableBorderLight, LINE_SEAM, 1, LINE_SEAM, 0},
    {ImGuiCol_TableRowBg, BG_PANEL, 0, BG_PANEL, 0},
    {ImGuiCol_TableRowBgAlt, TEXT_1, 0.025f, TEXT_1, 0},
    {ImGuiCol_TextLink, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_TextSelectedBg, ACCENT, 0.35f, ACCENT, 0},
    {ImGuiCol_DragDropTarget, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_NavCursor, ACCENT, 1, ACCENT, 0},
    {ImGuiCol_NavWindowingHighlight, ACCENT, 0.7f, ACCENT, 0},
    {ImGuiCol_NavWindowingDimBg, LINE_SHADOW, 0.6f, LINE_SHADOW, 0},
    {ImGuiCol_ModalWindowDimBg, LINE_SHADOW, 1, LINE_SHADOW, 0},
};

// The theme's [imgui] colours go over the ones made from the tokens.
void fill_colours(const Theme& theme, ImVec4* colours) {
    for (const ColourUse& use : kColourUses) {
        ImVec4 first = theme.colours[use.token];
        ImVec4 second = theme.colours[use.mixWith];
        float keep = 1 - use.amount;
        colours[use.target] = {first.x * keep + second.x * use.amount, first.y * keep + second.y * use.amount,
                               first.z * keep + second.z * use.amount,
                               (first.w * keep + second.w * use.amount) * use.alpha};
    }
    for (const auto& [target, colour] : theme.imguiColours)
        colours[target] = colour;
}

static double luminance(ImVec4 colour) {
    auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(colour.x) + 0.7152 * linear(colour.y) + 0.0722 * linear(colour.z);
}
// WCAG 2, 1 to 21; the text's opacity is laid over the opaque background.
double contrast(ImVec4 text, ImVec4 background) {
    ImVec4 shown{text.x * text.w + background.x * (1 - text.w), text.y * text.w + background.y * (1 - text.w),
                 text.z * text.w + background.z * (1 - text.w), 1};
    double lighter = std::max(luminance(shown), luminance(background));
    double darker = std::min(luminance(shown), luminance(background));
    return (lighter + 0.05) / (darker + 0.05);
}
const char* token_name(Token token) {
    return kTokenNames[token];
}

// The Lucide icons the atlas holds: only these are loaded (all 1 962 would not fit a 1024 px atlas at 150 %), so an
// icon drawn anywhere must be listed here; check.py fails when one is missing (it would show as '?').
static const char* const kAtlasIcons[] = {
    ICON_LC_ANCHOR,
    ICON_LC_ARROW_DOWN_TO_LINE,
    ICON_LC_ATOM,
    ICON_LC_AUDIO_LINES,
    ICON_LC_BAN,
    ICON_LC_BOOK_OPEN,
    ICON_LC_BOX,
    ICON_LC_BRUSH,
    ICON_LC_CHEVRON_DOWN,
    ICON_LC_CIRCLE_CHECK,
    ICON_LC_CIRCLE_X,
    ICON_LC_CLIPBOARD_PASTE,
    ICON_LC_COMMAND,
    ICON_LC_COPY,
    ICON_LC_COPY_PLUS,
    ICON_LC_EYE,
    ICON_LC_EYE_OFF,
    ICON_LC_FILE_PLUS,
    ICON_LC_FOCUS,
    ICON_LC_FOLDER,
    ICON_LC_FOLDER_OPEN,
    ICON_LC_GRID_3X3,
    ICON_LC_HAMMER,
    ICON_LC_HISTORY,
    ICON_LC_IMPORT,
    ICON_LC_INFO,
    ICON_LC_KEYBOARD,
    ICON_LC_LAYERS,
    ICON_LC_LAYOUT_DASHBOARD,
    ICON_LC_LIBRARY,
    ICON_LC_LIGHTBULB,
    ICON_LC_LIST_CHECKS,
    ICON_LC_LIST_TREE,
    ICON_LC_LOCK,
    ICON_LC_LOCK_OPEN,
    ICON_LC_LOG_OUT,
    ICON_LC_MAP_PIN,
    ICON_LC_MONITOR,
    ICON_LC_MOUNTAIN,
    ICON_LC_MOUSE_POINTER_2,
    ICON_LC_MOVE,
    ICON_LC_PACKAGE,
    ICON_LC_PALETTE,
    ICON_LC_PANEL_BOTTOM_OPEN,
    ICON_LC_PLAY,
    ICON_LC_REDO_2,
    ICON_LC_ROTATE_CW,
    ICON_LC_RULER,
    ICON_LC_SAVE,
    ICON_LC_SCALE_3D,
    ICON_LC_SCALING,
    ICON_LC_SCROLL_TEXT,
    ICON_LC_SEARCH,
    ICON_LC_SETTINGS,
    ICON_LC_SHAPES,
    ICON_LC_SHIELD,
    ICON_LC_SLIDERS_HORIZONTAL,
    ICON_LC_SQUARE,
    ICON_LC_SQUARE_DASHED,
    ICON_LC_SQUARE_DOT,
    ICON_LC_SQUARE_PLUS,
    ICON_LC_STAR,
    ICON_LC_SUN,
    ICON_LC_TRASH_2,
    ICON_LC_TRIANGLE_ALERT,
    ICON_LC_TRIANGLE_RIGHT,
    ICON_LC_UNDO_2,
    ICON_LC_VOLUME_2,
    ICON_LC_X,
};
// Latin with its supplement and extension A, Cyrillic, general punctuation, arrows.
static const ImWchar kTextRanges[] = {0x0020, 0x017F, 0x0400, 0x04FF, 0x2000, 0x206F, 0x2190, 0x21FF, 0};

static ImFont* add_font(const fs::path& path, float sizePixels, const ImFontConfig& config, const ImWchar* ranges,
                        std::vector<std::string>& problems) {
    if (!fs::exists(path)) {
        problems.push_back("font " + path.u8string() + " not found");
        return nullptr;
    }
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.u8string().c_str(), sizePixels, &config, ranges);
}
// Merges into the font added last.
static void merge_icons(const Theme& theme, const fs::path& fontFolder, float textSize, float uiScale,
                        const ImWchar* ranges, std::vector<std::string>& problems) {
    const FontFile& icons = theme.fonts[FONT_ICONS];
    float scale = textSize / theme.fonts[FONT_UI].size * uiScale;
    ImFontConfig config;
    config.MergeMode = true;
    config.PixelSnapH = true;
    config.GlyphMinAdvanceX = roundf(icons.size * scale);
    config.GlyphOffset.y = roundf(icons.offsetY * scale);
    add_font(fontFolder / icons.file, roundf(icons.size * scale), config, ranges, problems);
}
// The interface font goes first (ImGui's default). A missing interface font falls back to ImGui's own, any other
// missing font to the interface font, so the editor always runs.
std::vector<std::string> load_fonts(Theme& theme, const fs::path& fontFolder, float scale) {
    std::vector<std::string> problems;
    ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
    atlas.Clear();  // a reload builds the atlas again
    ImFontConfig config;
    const FontFile& ui = theme.fonts[FONT_UI];
    ImFont* uiFont = add_font(fontFolder / ui.file, roundf(ui.size * scale), config, kTextRanges, problems);
    if (!uiFont)
        uiFont = atlas.AddFontDefault();
    ImFontGlyphRangesBuilder builder;
    for (const char* icon : kAtlasIcons)
        builder.AddText(icon);
    ImVector<ImWchar> iconRanges;
    builder.BuildRanges(&iconRanges);
    merge_icons(theme, fontFolder, ui.size, scale, iconRanges.Data, problems);
    theme.loaded[FONT_UI] = uiFont;
    theme.loaded[FONT_ICONS] = uiFont;
    for (Role role : {FONT_BOLD, FONT_HEAD, FONT_MONO}) {
        const FontFile& file = theme.fonts[role];
        ImFont* loaded = add_font(fontFolder / file.file, roundf(file.size * scale), config, kTextRanges, problems);
        theme.loaded[role] = loaded ? loaded : uiFont;
        if (loaded && role == FONT_BOLD) {
            std::vector<std::string> again;  // a missing icon file is named once, above
            merge_icons(theme, fontFolder, file.size, scale, iconRanges.Data, again);
        }
    }
    atlas.Build();  // now: the icon ranges live only until here
    return problems;
}

// col(), vec() and px() find the theme through ImGui's user data pointer.
static void apply(Theme& theme, float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style = theme.style;
    fill_colours(theme, style.Colors);
    style.ScaleAllSizes(scale);
    theme.scale = scale;
    ImGui::GetIO().UserData = &theme;
}
// The built-in theme, then themes\rough_dark.ini next to the exe, then the user's theme.ini next to the settings;
// problems go to the log.
void setup(Theme& theme, const fs::path& exeDir, const fs::path& settingsDir, float scale, Log& log,
           ID3D11Device* device) {
    ImTextureID grain = theme.grain ? theme.grain : make_grain(device);
    theme = default_theme();
    theme.grain = grain;
    fs::path shipped = exeDir / "themes" / "rough_dark.ini";
    fs::path user = settingsDir / "theme.ini";
    for (const fs::path& path : {shipped, user}) {
        if (path == user && !fs::exists(path))
            continue;  // the user's file is optional
        for (const std::string& problem : load_theme(theme, path))
            logln(log, "theme " + path.u8string() + ": " + problem);
    }
    apply(theme, scale);
    for (const std::string& problem : load_fonts(theme, exeDir / "fonts", scale))
        logln(log, "theme: " + problem + ", ImGui's own font is used instead");
}

// A large screen left at a low Windows scale is raised by its height, so the text keeps nearly its size on screen.
float auto_scale(float dpi, int screenHeight) {
    float bySize = screenHeight > 2000 ? 1.75f : screenHeight > 1600 ? 1.5f : screenHeight > 1200 ? 1.25f : 1.f;
    return std::max(dpi, bySize);
}
// chosen 0: Auto.
float ui_scale(float chosen, float dpi, int screenHeight) {
    return chosen > 0 ? chosen : auto_scale(dpi, screenHeight);
}
std::string scale_name(float chosen) {
    return chosen > 0 ? std::to_string((int)lroundf(chosen * 100)) + " %" : "Auto";
}

const Theme& current() {
    static const Theme kBuiltIn = default_theme();
    const Theme* applied = ImGui::GetCurrentContext() ? (const Theme*)ImGui::GetIO().UserData : nullptr;
    return applied ? *applied : kBuiltIn;
}
// alpha multiplies the token's own and, as with ImGui's colours, the style's: disabled widgets fade.
ImU32 col(Token token, float alpha) {
    ImVec4 colour = current().colours[token];
    colour.w *= alpha * (ImGui::GetCurrentContext() ? ImGui::GetStyle().Alpha : 1);
    return ImGui::ColorConvertFloat4ToU32(colour);
}
ImVec4 vec(Token token) {
    return current().colours[token];
}
// size: pixels at 100 %.
float px(float size) {
    return size * current().scale;
}
// The names get this share of a names-and-values panel's width, clamped to these pixels at 100 %.
static constexpr float kNameShare = 0.4f;
static constexpr float kNameLeast = 90;
static constexpr float kNameMost = 170;
float value_width(float panelWidth) {
    return panelWidth - std::clamp(panelWidth * kNameShare, px(kNameLeast), px(kNameMost));
}
void push_menu_style() {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, px(current().menuSpacing)});
}
void pop_menu_style() {
    ImGui::PopStyleVar();
}
// ImGui's current font before the theme's fonts are loaded.
ImFont* font(Role role) {
    ImFont* loaded = current().loaded[role];
    return loaded ? loaded : ImGui::GetFont();
}

}  // namespace theme
