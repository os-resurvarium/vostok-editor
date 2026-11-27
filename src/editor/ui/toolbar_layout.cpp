#include "ui/toolbar_layout.h"
#include <initializer_list>

float toolbar_width(const ToolbarWidths& widths, const ToolbarLayout& layout) {
    float width = widths.kept + widths.gap + widths.play[(int)layout.playForm];
    for (size_t index = (size_t)layout.moved; index < widths.movable.size(); index++)
        width += widths.movable[index];
    if (layout.moved > 0)
        width += widths.gap + widths.overflow;
    return width;
}

// From the most shown to the least: the movable groups go one by one, then the button shrinks. When nothing fits,
// the smallest layout: the bar then cuts the kept groups, never the button.
ToolbarLayout fit_toolbar(const ToolbarWidths& widths, float available) {
    ToolbarLayout layout;
    int movableCount = (int)widths.movable.size();
    for (; layout.moved < movableCount; layout.moved++)
        if (toolbar_width(widths, layout) <= available)
            return layout;
    for (PlayForm form : {PlayForm::Full, PlayForm::Short, PlayForm::Icon}) {
        layout.playForm = form;
        if (toolbar_width(widths, layout) <= available)
            return layout;
    }
    return layout;
}
