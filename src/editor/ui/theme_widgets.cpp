// Widgets in the theme's look: they take plain text, draw with the tokens' colours and keep nothing between frames.
#include "ui/theme.h"
#include <imgui_internal.h>

namespace theme {

float icon_button_width() {
    return ImGui::GetFrameHeight() + px(6);
}
bool icon_button(const char* id, const char* icon, bool on) {
    ImVec2 size{icon_button_width(), ImGui::GetFrameHeight()};
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + size.x, low.y + size.y};
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (on || hovered)
        drawList->AddRectFilled(low, high, col(on ? ACCENT_WASH : BG_HOVER), ImGui::GetStyle().FrameRounding);
    if (on)
        drawList->AddRectFilled({low.x + px(6), high.y - px(2)}, {high.x - px(6), high.y}, col(ACCENT));
    ImVec2 iconSize = ImGui::CalcTextSize(icon);
    drawList->AddText({low.x + (size.x - iconSize.x) / 2, low.y + (size.y - iconSize.y) / 2},
                      col(on        ? ACCENT
                          : hovered ? TEXT_1
                                    : TEXT_2),
                      icon);
    return clicked;
}

// Capitals of ASCII letters only, cut to the buffer; the part of a label before "##".
static void capitals(const char* label, char* out, size_t size) {
    const char* end = ImGui::FindRenderedTextEnd(label);
    size_t length = std::min((size_t)(end - label), size - 1);
    for (size_t index = 0; index < length; index++)
        out[index] = (char)toupper((unsigned char)label[index]);
    out[length] = 0;
}
static bool disabled() {
    return (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
}

bool toggle(const char* label, bool* on) {
    const ImGuiStyle& style = ImGui::GetStyle();
    float frame = ImGui::GetFrameHeight();
    float trackHeight = roundf(frame * 0.72f);
    float trackWidth = roundf(trackHeight * 1.875f);
    ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, true);
    ImVec2 low = ImGui::GetCursorScreenPos();
    float width = trackWidth + (labelSize.x > 0 ? style.ItemInnerSpacing.x + labelSize.x : 0);
    bool clicked = ImGui::InvisibleButton(label, {width, frame});
    if (clicked)
        *on = !*on;
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImVec2 track{low.x, low.y + (frame - trackHeight) / 2};
    ImU32 trackColour = *on ? col(hovered ? ACCENT_HI : ACCENT) : col(hovered ? TEXT_3 : LINE_EDGE);
    drawList->AddRectFilled(track, {track.x + trackWidth, track.y + trackHeight}, trackColour, trackHeight / 2);
    float radius = trackHeight / 2 - 2;
    float knobX = *on ? track.x + trackWidth - 2 - radius : track.x + 2 + radius;
    drawList->AddCircleFilled({knobX, track.y + trackHeight / 2}, radius, col(*on ? ACCENT_INK : TEXT_2));
    if (labelSize.x > 0)
        drawList->AddText({low.x + trackWidth + style.ItemInnerSpacing.x, low.y + style.FramePadding.y}, col(TEXT_1),
                          label, ImGui::FindRenderedTextEnd(label));
    return clicked;
}

// count -1: none. The caller switches it; a right click is the caller's too (the chip is the last item).
bool chip(const char* label, bool on, int count) {
    const ImGuiStyle& style = ImGui::GetStyle();
    char number[16] = "";
    if (count >= 0)
        snprintf(number, sizeof number, "%d", count);
    ImVec2 textSize = ImGui::CalcTextSize(label, nullptr, true);
    ImGui::PushFont(font(FONT_MONO));
    float numberWidth = count >= 0 ? ImGui::CalcTextSize(number).x + style.ItemInnerSpacing.x : 0;
    ImGui::PopFont();
    float padding = style.FramePadding.x + 1;
    ImVec2 size{textSize.x + numberWidth + 2 * padding, ImGui::GetTextLineHeight() + 6};
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + size.x, low.y + size.y};
    bool clicked = ImGui::InvisibleButton(label, size);
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(low, high, col(on ? ACCENT_WASH : hovered ? BG_HOVER : BG_RAISED), 3);
    drawList->AddRect(low, high, col(on ? ACCENT : LINE_EDGE), 3);
    float textY = low.y + 3;
    drawList->AddText({low.x + padding, textY}, col(on || hovered ? TEXT_1 : TEXT_2), label,
                      ImGui::FindRenderedTextEnd(label));
    if (count >= 0)
        drawList->AddText(font(FONT_MONO), font(FONT_MONO)->FontSize,
                          {low.x + padding + textSize.x + style.ItemInnerSpacing.x, textY}, col(on ? TEXT_2 : TEXT_3),
                          number);
    return clicked;
}

void section_header(const char* label) {
    char text[96];
    capitals(label, text, sizeof text);
    ImGui::Dummy({0, ImGui::GetStyle().ItemSpacing.y});
    ImGui::PushFont(font(FONT_HEAD));
    ImVec2 low = ImGui::GetCursorScreenPos();
    float height = ImGui::GetTextLineHeight();
    float tick = roundf(height * 0.7f);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float top = low.y + (height - tick) / 2;
    drawList->AddRectFilled({low.x, top}, {low.x + tick, top + 2}, col(ACCENT));
    drawList->AddRectFilled({low.x, top}, {low.x + 2, top + tick}, col(ACCENT));
    float textX = low.x + tick + 6;
    drawList->AddText({textX, low.y}, col(TEXT_2), text);
    float lineX = textX + ImGui::CalcTextSize(text).x + 8;
    float right = low.x + ImGui::GetContentRegionAvail().x;
    if (lineX < right)
        drawList->AddLine({lineX, low.y + height / 2}, {right, low.y + height / 2}, col(LINE_SEAM));
    ImGui::Dummy({std::max(1.f, right - low.x), height});
    ImGui::PopFont();
}

static void chamfered(ImVec2 low, ImVec2 high, float cut, ImVec2* points) {
    points[0] = {low.x + cut, low.y};
    points[1] = {high.x, low.y};
    points[2] = {high.x, high.y - cut};
    points[3] = {high.x - cut, high.y};
    points[4] = {low.x, high.y};
    points[5] = {low.x, low.y + cut};
}
// Returns the corner count; out holds at most count + 4 corners.
static int clip_between(const ImVec2* points, int count, float left, float right, ImVec2* out) {
    ImVec2 middle[12];
    // One side at a time: keep the corners inside, add the crossing points of the edges that cross the line.
    auto clip = [](const ImVec2* in, int inCount, float edge, bool keepLeft, ImVec2* result) {
        int made = 0;
        for (int index = 0; index < inCount; index++) {
            ImVec2 from = in[index], to = in[(index + 1) % inCount];
            bool fromInside = keepLeft ? from.x <= edge : from.x >= edge;
            bool toInside = keepLeft ? to.x <= edge : to.x >= edge;
            if (fromInside)
                result[made++] = from;
            if (fromInside != toInside) {
                float share = (edge - from.x) / (to.x - from.x);
                result[made++] = {edge, from.y + (to.y - from.y) * share};
            }
        }
        return made;
    };
    int kept = clip(points, count, left, false, middle);
    return clip(middle, kept, right, true, out);
}
static int button_shape(ImVec2 low, ImVec2 high, ImVec2* points) {
    if (current().look.chamfer) {
        chamfered(low, high, 6, points);
        return 6;
    }
    points[0] = low;
    points[1] = {high.x, low.y};
    points[2] = high;
    points[3] = {low.x, high.y};
    return 4;
}
// A band of 40 % of the width sweeping with ImGui's clock; still in headless pictures.
static void sweep(float left, float right, float& from, float& to) {
    float width = right - left;
    float phase = current().still ? 0.5f : (float)fmod(ImGui::GetTime() * 0.8, 1.0);
    from = left + (phase * 1.4f - 0.4f) * width;
    to = from + width * 0.4f;
    from = std::max(from, left);
    to = std::min(to, right);
}
static void fill_between(ImDrawList* drawList, const ImVec2* points, int count, float left, float right, ImU32 colour) {
    ImVec2 part[12];
    int corners = clip_between(points, count, left, right, part);
    if (corners >= 3 && right > left)
        drawList->AddConvexPolyFilled(part, corners, colour);
}

// fraction 0 to 1 (below 0: no fill); moving: a sweeping band.
bool task_button(const char* label, ButtonState state, float fraction, bool moving, float width) {
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + width, low.y + ImGui::GetFrameHeight()};
    bool clicked = ImGui::InvisibleButton(label, {width, high.y - low.y});
    bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive(), off = disabled();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImVec2 shape[6];
    int corners = button_shape(low, high, shape);
    Token text = TEXT_1;
    if (state == BUTTON_IDLE) {
        Token top = off ? BG_PRESS : held ? ACCENT_LO : ACCENT_HI;
        Token bottom = off ? BG_RAISED : held || hovered ? ACCENT : ACCENT_LO;
        int firstVertex = drawList->VtxBuffer.Size;
        drawList->AddConvexPolyFilled(shape, corners, col(top));
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(drawList, firstVertex, drawList->VtxBuffer.Size, low,
                                                      {low.x, high.y}, col(top), col(bottom));
        text = off ? TEXT_3 : ACCENT_INK;
    } else {
        Token body = state == BUTTON_FAILED ? ERROR_FILL : held ? BG_PRESS : hovered ? BG_HOVER : BG_RAISED;
        drawList->AddConvexPolyFilled(shape, corners, col(body));
        if (fraction >= 0)
            fill_between(drawList, shape, corners, low.x, low.x + width * std::min(fraction, 1.f), col(ACCENT, 0.45f));
        if (moving) {
            float from = 0, to = 0;
            sweep(low.x, high.x, from, to);
            fill_between(drawList, shape, corners, from, to, col(ACCENT, 0.3f));
        }
        drawList->AddPolyline(shape, corners, col(state == BUTTON_STOP ? ACCENT : LINE_EDGE), ImDrawFlags_Closed, 1);
        text = state == BUTTON_STOP ? ACCENT : TEXT_1;
    }
    char capital[96];
    capitals(label, capital, sizeof capital);
    ImGui::PushFont(font(FONT_BOLD));
    ImGui::PushStyleColor(ImGuiCol_Text, vec(text));
    ImVec2 textSize = ImGui::CalcTextSize(capital);
    float margin = px(8);
    ImVec2 at{low.x + std::max(margin, (width - textSize.x) / 2), low.y + (high.y - low.y - textSize.y) / 2};
    float textRight = high.x - margin;
    ImGui::RenderTextEllipsis(drawList, at, {textRight, high.y}, textRight, textRight, capital, nullptr, nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    return clicked;
}

// fraction below 0: the job cannot say, so a band sweeps instead.
void progress_bar(float fraction, ImVec2 size, const char* overlay) {
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + size.x, low.y + size.y};
    ImGui::Dummy(size);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float rounding = std::min(2.f, size.y / 2);
    drawList->AddRectFilled(low, high, col(BG_WELL), rounding);
    if (fraction >= 0)
        drawList->AddRectFilled(low, {low.x + size.x * std::min(fraction, 1.f), high.y}, col(ACCENT), rounding);
    else {
        float from = 0, to = 0;
        sweep(low.x, high.x, from, to);
        if (to > from)
            drawList->AddRectFilled({from, low.y}, {to, high.y}, col(ACCENT, 0.7f), rounding);
    }
    drawList->AddRect(low, high, col(LINE_EDGE), rounding);
    if (!overlay || !overlay[0])
        return;
    ImVec2 textSize = ImGui::CalcTextSize(overlay);
    ImVec2 at{low.x + std::max(4.f, (size.x - textSize.x) / 2), low.y + (size.y - textSize.y) / 2};
    ImGui::PushStyleColor(ImGuiCol_Text, vec(TEXT_1));
    ImGui::RenderTextEllipsis(drawList, at, {high.x - 4, high.y}, high.x - 4, high.x - 4, overlay, nullptr, nullptr);
    ImGui::PopStyleColor();
}

bool primary_button(const char* label) {
    char text[64];
    capitals(label, text, sizeof text);
    ImGui::PushFont(font(FONT_BOLD));
    ImVec2 textSize = ImGui::CalcTextSize(text);
    ImGui::PopFont();
    ImVec2 size{textSize.x + 28, ImGui::GetFrameHeight()};
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + size.x, low.y + size.y};
    bool off = disabled();
    bool clicked = ImGui::InvisibleButton(label, size);
    bool hovered = ImGui::IsItemHovered();
    bool held = ImGui::IsItemActive();
    Token top = off ? BG_PRESS : held ? ACCENT_LO : ACCENT_HI;
    Token bottom = off ? BG_RAISED : held ? ACCENT : hovered ? ACCENT : ACCENT_LO;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    int firstVertex = drawList->VtxBuffer.Size;
    if (current().look.chamfer) {
        ImVec2 points[6];
        chamfered(low, high, 6, points);
        drawList->AddConvexPolyFilled(points, 6, col(top));
    } else
        drawList->AddRectFilled(low, high, col(top), ImGui::GetStyle().FrameRounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(drawList, firstVertex, drawList->VtxBuffer.Size, low, {low.x, high.y},
                                                  col(top), col(bottom));
    ImGui::PushFont(font(FONT_BOLD));
    drawList->AddText({low.x + (size.x - textSize.x) / 2, low.y + (size.y - textSize.y) / 2},
                      col(off ? TEXT_3 : ACCENT_INK), text);
    ImGui::PopFont();
    return clicked;
}

// key: on a line of its own in text 3 mono (null or empty: none).
void item_tooltip(const char* text, const char* key) {
    if (!ImGui::BeginItemTooltip())
        return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
    ImGui::TextUnformatted(text);
    if (key && key[0]) {
        ImGui::PushFont(font(FONT_MONO));
        ImGui::TextColored(vec(TEXT_3), "%s", key);
        ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// The icon tells it from the accent, which has the same hue.
void warning(const char* format, ...) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(WARN));
    ImGui::TextUnformatted(ICON_LC_TRIANGLE_ALERT);
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    va_list arguments;
    va_start(arguments, format);
    ImGui::TextWrappedV(format, arguments);
    va_end(arguments);
    ImGui::PopStyleColor();
}

// The caller writes the names in capitals.
void table_headers() {
    ImGui::PushFont(font(FONT_BOLD));
    ImGui::PushStyleColor(ImGuiCol_Text, vec(TEXT_3));
    ImGui::TableHeadersRow();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

}  // namespace theme
