// Readability follows WCAG 2 contrast: 4.5 for text, 3 for disabled text.
#include "test.h"
#include "ui/theme.h"

using namespace theme;

static void read_shipped(Theme& target) {
    std::vector<std::string> problems = load_theme(target, fs::path(VOSTOK_TEST_DATA) / "themes" / "rough_dark.ini");
    CHECK_EQ(problems.size(), 0u);
    for (const std::string& problem : problems)
        test::fail(__FILE__, __LINE__, problem);
}
static bool same(ImVec4 first, ImVec4 second) {
    return first.x == second.x && first.y == second.y && first.z == second.z && first.w == second.w;
}

TEST(theme_file_holds_every_token_with_the_built_in_values) {
    Theme builtIn = default_theme();
    Theme loaded = default_theme();
    for (ImVec4& colour : loaded.colours)
        colour = {-1, -1, -1, -1};  // a token the file does not name stays at -1
    read_shipped(loaded);
    for (int token = 0; token < TOKEN_COUNT; token++)
        if (!same(loaded.colours[token], builtIn.colours[token]))
            test::fail(__FILE__, __LINE__, std::string("token ") + token_name((Token)token) + " differs");
    // The sizes: the file read over ImGui's own style must give the built-in sizes.
    Theme sizes = default_theme();
    sizes.style = ImGuiStyle();
    sizes.menuSpacing = 0;
    for (FontFile& font : sizes.fonts)
        font = FontFile{};
    read_shipped(sizes);
    for (int role = 0; role < ROLE_COUNT; role++)
        CHECK(sizes.fonts[role].file == builtIn.fonts[role].file &&
              sizes.fonts[role].size == builtIn.fonts[role].size &&
              sizes.fonts[role].offsetY == builtIn.fonts[role].offsetY);
    const ImGuiStyle& want = builtIn.style;
    const ImGuiStyle& got = sizes.style;
    for (auto pair : {&ImGuiStyle::WindowPadding, &ImGuiStyle::FramePadding, &ImGuiStyle::ItemSpacing,
                      &ImGuiStyle::ItemInnerSpacing, &ImGuiStyle::CellPadding, &ImGuiStyle::SeparatorTextPadding})
        CHECK((got.*pair).x == (want.*pair).x && (got.*pair).y == (want.*pair).y);
    for (auto number :
         {&ImGuiStyle::IndentSpacing, &ImGuiStyle::ScrollbarSize, &ImGuiStyle::GrabMinSize, &ImGuiStyle::WindowRounding,
          &ImGuiStyle::ChildRounding, &ImGuiStyle::PopupRounding, &ImGuiStyle::FrameRounding, &ImGuiStyle::GrabRounding,
          &ImGuiStyle::TabRounding, &ImGuiStyle::ScrollbarRounding, &ImGuiStyle::WindowBorderSize,
          &ImGuiStyle::FrameBorderSize, &ImGuiStyle::PopupBorderSize, &ImGuiStyle::TabBorderSize,
          &ImGuiStyle::TabBarBorderSize, &ImGuiStyle::TabBarOverlineSize, &ImGuiStyle::SeparatorTextBorderSize,
          &ImGuiStyle::DockingSeparatorSize, &ImGuiStyle::DisabledAlpha})
        CHECK_EQ(got.*number, want.*number);
    CHECK_EQ(sizes.menuSpacing, builtIn.menuSpacing);
    CHECK_EQ(sizes.look.grain, builtIn.look.grain);
    CHECK_EQ(sizes.imguiColours.size(), 0u);
}

TEST(theme_user_file_overrides_keys_and_names_its_problems) {
    Theme user = default_theme();
    std::vector<std::string> problems = read_theme(user, "; mine\n[colour]\naccent = #ff000080 ; half red\n"
                                                         "[size]\nframe.padding = 9 5\nindent = 20\n"
                                                         "[look]\ngrain = 0\nbrackets = off\n"
                                                         "[imgui]\nTableRowBgAlt = #00ff00\n"
                                                         "[colour]\nnot.a.token = #000000\naccent.hi = red\n");
    CHECK(same(user.colours[ACCENT], {1, 0, 0, 128 / 255.f}));
    CHECK_EQ(user.style.FramePadding.x, 9.f);
    CHECK_EQ(user.style.FramePadding.y, 5.f);
    CHECK_EQ(user.style.IndentSpacing, 20.f);
    CHECK_EQ(user.look.grain, 0.f);
    CHECK(!user.look.brackets);
    CHECK_EQ(problems.size(), 2u);  // the unknown token and the colour that is not one
    ImVec4 colours[ImGuiCol_COUNT];
    fill_colours(user, colours);
    CHECK(same(colours[ImGuiCol_TableRowBgAlt], {0, 1, 0, 1}));
    CHECK(same(colours[ImGuiCol_CheckMark], user.colours[ACCENT]));
}

TEST(theme_text_tokens_are_readable_on_their_backgrounds) {
    Theme shipped = default_theme();
    read_shipped(shipped);
    const ImVec4* colours = shipped.colours;
    // Text 1 and 2, the accent and success go anywhere; text 3 and error text never on a hovered or selected row.
    const Token anywhere[] = {BG_WELL, BG_BASE, BG_PANEL, BG_RAISED, BG_HOVER, BG_PRESS, ACCENT_WASH};
    const Token still[] = {BG_WELL, BG_BASE, BG_PANEL, BG_RAISED};
    auto expect = [&](Token text, const Token* backgrounds, size_t count, double least, float alpha) {
        for (size_t index = 0; index < count; index++) {
            ImVec4 shown = colours[text];
            shown.w *= alpha;
            double ratio = contrast(shown, colours[backgrounds[index]]);
            if (ratio < least)
                test::fail(__FILE__, __LINE__,
                           std::string(token_name(text)) + " on " + token_name(backgrounds[index]) + ": " +
                               std::to_string(ratio) + ", needs " + std::to_string(least));
        }
    };
    for (Token text : {TEXT_1, TEXT_2, ACCENT, OK})
        expect(text, anywhere, std::size(anywhere), 4.5, 1);
    for (Token text : {TEXT_3, ERROR_TEXT, WARN, KIND_MODELS, KIND_PARTICLES, KIND_TEXTURES, KIND_MATERIALS,
                       KIND_SOUNDS, KIND_PREFABS})
        expect(text, still, std::size(still), 4.5, 1);
    const Token disabledOn[] = {BG_PANEL, BG_RAISED};
    expect(TEXT_1, disabledOn, std::size(disabledOn), 3, shipped.style.DisabledAlpha);
    const Token amber[] = {ACCENT, ACCENT_HI};
    expect(ACCENT_INK, amber, std::size(amber), 4.5, 1);
    CHECK_NEAR(contrast({1, 1, 1, 1}, {0, 0, 0, 1}), 21.0, 1e-9);
}

// Loads a theme's fonts into a context of its own (no window or device: the atlas is built on the CPU).
static std::vector<std::string> fonts_at(Theme& target, const fs::path& folder, float dpi, int& width, int& height) {
    ImGui::CreateContext();
    std::vector<std::string> problems = load_fonts(target, folder, dpi);
    width = ImGui::GetIO().Fonts->TexWidth;
    height = ImGui::GetIO().Fonts->TexHeight;
    return problems;
}

TEST(theme_fonts_hold_cyrillic_the_em_dash_and_icons_in_a_small_atlas) {
    Theme fonts = default_theme();
    int width = 0;
    int height = 0;
    std::vector<std::string> problems = fonts_at(fonts, VOSTOK_TEST_FONTS, 1.5f, width, height);
    CHECK_EQ(problems.size(), 0u);
    CHECK(width <= 1024 && height <= 1024);  // at 150 % screen scale
    ImFont* ui = fonts.loaded[FONT_UI];
    CHECK(ui && ui->FindGlyphNoFallback(0x0416));  // Cyrillic Zhe
    CHECK(ui && ui->FindGlyphNoFallback(0x2014));  // em dash, the mark of a mixed value
    CHECK(ui && ui->FindGlyphNoFallback(0xe193));  // the warning triangle, merged from Lucide
    CHECK_EQ(ui ? ui->FontSize : 0.f, 21.f);       // 14 px at 150 %
    CHECK(fonts.loaded[FONT_MONO] != ui && fonts.loaded[FONT_HEAD] != ui && fonts.loaded[FONT_BOLD] != ui);
    ImGui::DestroyContext();
}

TEST(theme_fonts_fall_back_to_imgui_s_own_when_files_are_missing) {
    Theme fonts = default_theme();
    int width = 0;
    int height = 0;
    std::vector<std::string> problems = fonts_at(fonts, test::scratch() / "no fonts here", 1, width, height);
    CHECK_EQ(problems.size(), 5u);  // every role named
    CHECK(fonts.loaded[FONT_UI] != nullptr);
    CHECK(fonts.loaded[FONT_MONO] == fonts.loaded[FONT_UI]);
    ImGui::DestroyContext();
}

TEST(theme_grain_is_the_same_every_time_warm_and_faint_on_average) {
    std::vector<uint32_t> first = grain_pixels();
    std::vector<uint32_t> second = grain_pixels();
    CHECK_EQ(first.size(), (size_t)256 * 256);
    CHECK(first == second);  // a fixed seed: every picture shows the same grain
    double alphaSum = 0;
    uint32_t lowest = 255;
    uint32_t highest = 0;
    for (uint32_t pixel : first) {
        CHECK_EQ(pixel & 0xffffff, 0xbfe6ffu);  // the warm tint (ABGR)
        uint32_t alpha = pixel >> 24;
        alphaSum += alpha;
        lowest = std::min(lowest, alpha);
        highest = std::max(highest, alpha);
    }
    double mean = alphaSum / first.size();
    CHECK(mean > 110 && mean < 145);  // noise around the middle: the theme's grain value is the most it adds
    CHECK(lowest < 40 && highest > 215);
}

TEST(theme_scale_follows_the_screen_or_the_choice) {
    CHECK_EQ(auto_scale(1, 1080), 1.f);      // 1080p at 100 %
    CHECK_EQ(auto_scale(1, 1440), 1.25f);    // 1440p at 100 %
    CHECK_EQ(auto_scale(1, 2160), 1.75f);    // 2160p at 100 %
    CHECK_EQ(auto_scale(1.5f, 1080), 1.5f);  // Windows' display scale wins when it is larger
    CHECK_EQ(auto_scale(1.5f, 2160), 1.75f);
    CHECK_EQ(ui_scale(1.1f, 2, 2160), 1.1f);  // a chosen scale is kept
    CHECK_EQ(ui_scale(0, 1, 1440), 1.25f);    // 0 is Auto
    CHECK(scale_name(0) == "Auto" && scale_name(1.25f) == "125 %");
    // Without a context the scale is 1: a narrow panel keeps 90 px for the names, a wide one gives the room to values.
    CHECK_EQ(px(10), 10.f);
    CHECK_EQ(value_width(200), 110.f);
    CHECK_EQ(value_width(300), 180.f);
    CHECK_EQ(value_width(1000), 830.f);
}
