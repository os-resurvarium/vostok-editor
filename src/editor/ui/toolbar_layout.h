// No ImGui here, so unit tests can run it.
#pragma once
#include <vector>

// Widest first.
enum class PlayForm {
    Full,
    Short,
    Icon
};
constexpr int kPlayFormCount = 3;

// Pixels at the current interface scale.
struct ToolbarWidths {
    float kept = 0;                // the groups that always stay in the bar
    std::vector<float> movable;    // the groups that give way, in the order they give way
    float play[kPlayFormCount]{};  // the Bake and Play button in each form (PlayForm's order)
    float overflow = 0;            // the button that opens the moved groups
    float gap = 0;                 // the space before the overflow button and before the Bake and Play button
};

// moved: how many movable groups went into the overflow popup, the first ones in the order they give way.
struct ToolbarLayout {
    PlayForm playForm = PlayForm::Full;
    int moved = 0;
};

float toolbar_width(const ToolbarWidths& widths, const ToolbarLayout& layout);
ToolbarLayout fit_toolbar(const ToolbarWidths& widths, float available);
