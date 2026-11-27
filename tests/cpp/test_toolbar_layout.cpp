#include "test.h"
#include "ui/toolbar_layout.h"

namespace {
// A toolbar like the editor's at 100 %: kept groups, the fly presets and then the snap group give way. Its full width
// is 600 + 120 + 300 + 8 + 210 = 1238.
ToolbarWidths sample_widths() {
    ToolbarWidths widths;
    widths.kept = 600;
    widths.movable = {120, 300};
    widths.play[(int)PlayForm::Full] = 210;
    widths.play[(int)PlayForm::Short] = 100;
    widths.play[(int)PlayForm::Icon] = 40;
    widths.overflow = 26;
    widths.gap = 8;
    return widths;
}
bool is_layout(const ToolbarLayout& layout, PlayForm form, int moved) {
    return layout.playForm == form && layout.moved == moved;
}
}  // namespace

TEST(toolbar_at_full_width_shows_every_group_and_the_full_button) {
    ToolbarWidths widths = sample_widths();
    CHECK(is_layout(fit_toolbar(widths, 1238), PlayForm::Full, 0));
    CHECK(is_layout(fit_toolbar(widths, 4000), PlayForm::Full, 0));
    CHECK_EQ(toolbar_width(widths, ToolbarLayout{}), 1238.f);
}

TEST(toolbar_moves_groups_in_their_order_before_the_button_shrinks) {
    ToolbarWidths widths = sample_widths();
    // Presets moved: 600 + 300 + 8 + 210 + 8 + 26 = 1152.
    CHECK(is_layout(fit_toolbar(widths, 1237), PlayForm::Full, 1));
    CHECK(is_layout(fit_toolbar(widths, 1152), PlayForm::Full, 1));
    // Snap moved too: 600 + 8 + 210 + 8 + 26 = 852.
    CHECK(is_layout(fit_toolbar(widths, 1151), PlayForm::Full, 2));
    CHECK(is_layout(fit_toolbar(widths, 852), PlayForm::Full, 2));
}

TEST(toolbar_button_shrinks_to_a_short_state_then_to_its_icon) {
    ToolbarWidths widths = sample_widths();
    // Short: 600 + 8 + 100 + 8 + 26 = 742; icon only: 600 + 8 + 40 + 8 + 26 = 682.
    CHECK(is_layout(fit_toolbar(widths, 851), PlayForm::Short, 2));
    CHECK(is_layout(fit_toolbar(widths, 742), PlayForm::Short, 2));
    CHECK(is_layout(fit_toolbar(widths, 741), PlayForm::Icon, 2));
    CHECK(is_layout(fit_toolbar(widths, 682), PlayForm::Icon, 2));
}

TEST(toolbar_keeps_the_icon_button_when_nothing_fits) {
    ToolbarWidths widths = sample_widths();
    CHECK(is_layout(fit_toolbar(widths, 681), PlayForm::Icon, 2));
    CHECK(is_layout(fit_toolbar(widths, 0), PlayForm::Icon, 2));
    CHECK(is_layout(fit_toolbar(widths, -50), PlayForm::Icon, 2));
}

TEST(toolbar_without_movable_groups_needs_no_overflow_button) {
    ToolbarWidths widths = sample_widths();
    widths.movable.clear();
    CHECK(is_layout(fit_toolbar(widths, 818), PlayForm::Full, 0));
    CHECK(is_layout(fit_toolbar(widths, 708), PlayForm::Short, 0));
    CHECK(is_layout(fit_toolbar(widths, 100), PlayForm::Icon, 0));
}

TEST(toolbar_not_yet_measured_shows_everything) {
    // The first frame (or the first after a new interface scale) knows no group's width: all stay, and get measured.
    ToolbarWidths widths = sample_widths();
    widths.kept = 0;
    widths.movable = {0, 0};
    CHECK(is_layout(fit_toolbar(widths, 300), PlayForm::Full, 0));
}
