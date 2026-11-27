// When the bar is short of room, groups move into an overflow popup (toolbar_layout.h); Bake / Play always stays.
#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/measure.h"
#include "tools/viewport.h"
#include <imgui_internal.h>

// Pixels at 100 %.
static constexpr float kGroupGap = 8;

static void command_button(CommandContext& context, const char* id, const char* icon, const char* tooltip = nullptr) {
    const CommandRegistry& registry = context.ui.commands;
    int command = find_command(registry, id);
    if (command < 0)
        return;
    ImGui::BeginDisabled(!command_enabled(registry, command, context));
    if (theme::icon_button(id, icon, command_checked(registry, command, context)))
        run_command(registry, command, context);
    ImGui::EndDisabled();
    std::string key = chord_text(registry.keys[command]);
    theme::item_tooltip(tooltip ? tooltip : registry.commands[command].name.c_str(),
                        key.empty() ? "no key (Help > Keyboard shortcuts sets one)" : key.c_str());
}
static void switch_button(const char* id, const char* icon, bool& on, const char* tooltip) {
    if (theme::icon_button(id, icon, on))
        on = !on;
    ImGui::SetItemTooltip("%s", tooltip);
}
static void toolbar_separator() {
    ImGui::SameLine(0, theme::px(kGroupGap));
    ImVec2 at = ImGui::GetCursorScreenPos();
    float height = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddLine({at.x, at.y + 2}, {at.x, at.y + height - 2}, theme::col(theme::LINE_EDGE));
    ImGui::Dummy({1, height});
    ImGui::SameLine(0, theme::px(kGroupGap));
}
static void toolbar_label(const char* label) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
}
static void toolbar_tools(CommandContext& context) {
    for (auto [id, icon] : {std::pair{"tools.select", ICON_LC_MOUSE_POINTER_2},
                            {"tools.place", ICON_LC_SQUARE_PLUS},
                            {"tools.brush", ICON_LC_BRUSH},
                            {"tools.measure", ICON_LC_RULER}}) {
        command_button(context, id, icon);
        ImGui::SameLine(0, 2);
    }
    if (theme::icon_button("tool options", ICON_LC_CHEVRON_DOWN, ImGui::IsPopupOpen("tool options")))
        ImGui::OpenPopup("tool options");
    ImGui::SetItemTooltip("the tool's options (ground, place and brush settings)");
    if (ImGui::BeginPopup("tool options")) {
        ui_tool_options(context.editor);
        ImGui::EndPopup();
    }
    toolbar_separator();
    for (auto [id, icon] : {std::pair{"tools.move", ICON_LC_MOVE},
                            {"tools.rotate", ICON_LC_ROTATE_CW},
                            {"tools.scale", ICON_LC_SCALE_3D}}) {
        command_button(context, id, icon);
        ImGui::SameLine(0, 2);
    }
    bool origin = context.editor.settings.pivotAtOrigin;
    command_button(context, "tools.pivot", origin ? ICON_LC_ANCHOR : ICON_LC_SQUARE_DOT,
                   origin ? "Pivot: the objects' origins (click: the models' centre)"
                          : "Pivot: the models' centre (click: the objects' origins)");
}
// The step nearest to the value is shown.
static bool step_combo(const char* id, float& value, const float* steps, const char* const* names, int count,
                       float width) {
    int current = 0;
    for (int index = 0; index < count; index++)
        if (fabsf(steps[index] - value) < fabsf(steps[current] - value))
            current = index;
    ImGui::SetNextItemWidth(width);
    if (!ImGui::Combo(id, &current, names, count))
        return false;
    value = steps[current];
    return true;
}
static void toolbar_snapping(EditTools& tools) {
    static const float kGrids[] = {0.1f, 0.25f, 0.5f, 1, 2, 5, 10};
    static const char* const kGridNames[] = {"0.1 m", "0.25 m", "0.5 m", "1 m", "2 m", "5 m", "10 m"};
    static const float kAngles[] = {5, 10, 15, 30, 45, 90};
    static const char* const kAngleNames[] = {"5 deg", "10 deg", "15 deg", "30 deg", "45 deg", "90 deg"};
    float stepWidth = ImGui::CalcTextSize("0.25 m").x + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x;
    toolbar_label("SNAP");
    switch_button("snap grid", ICON_LC_GRID_3X3, tools.snapGrid, "snap moves to the grid");
    ImGui::SameLine(0, 2);
    step_combo("##grid", tools.gridStep, kGrids, kGridNames, IM_ARRAYSIZE(kGrids), stepWidth);
    ImGui::SameLine(0, theme::px(kGroupGap));
    switch_button("snap angle", ICON_LC_TRIANGLE_RIGHT, tools.snapAngle, "snap turns to the angle step");
    ImGui::SameLine(0, 2);
    step_combo("##angle", tools.angleStep, kAngles, kAngleNames, IM_ARRAYSIZE(kAngles), stepWidth);
    ImGui::SameLine(0, theme::px(kGroupGap));
    switch_button("snap scale", ICON_LC_SCALING, tools.snapScale, "snap scaling to the scale step");
    ImGui::SameLine(0, 2);
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("0.000").x + 2 * ImGui::GetStyle().FramePadding.x);
    ImGui::DragFloat("##scale step", &tools.scaleStep, 0.01f, 0.01f, 1, "%.2f");
}
static void toolbar_fly_speed(Camera& camera) {
    toolbar_label("FLY");
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("000 m/s").x * 2);
    ImGui::SliderFloat("##fly speed", &camera.speed, 1, 500, "%.0f m/s", ImGuiSliderFlags_Logarithmic);
}
static void toolbar_fly_presets(Camera& camera) {
    static const float kPresets[] = {2, 10, 30, 100};
    for (float preset : kPresets) {
        ImGui::SameLine(0, 4);
        char label[16];
        snprintf(label, sizeof label, "%.0f", preset);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (ImGui::GetFrameHeight() - ImGui::GetTextLineHeight() - 6) / 2);
        if (theme::chip(label, fabsf(camera.speed - preset) < 0.5f))
            camera.speed = preset;
    }
}
// Cut where the bar's right end starts.
static void toolbar_measure(Editor& editor) {
    if (editor.tools.tool != T_MEASURE)
        return;
    MeasureTool& measure = editor.tools.measure;
    ImGui::SameLine(0, 24);
    if (ImGui::SmallButton("Clear"))
        measure.points.clear();
    ImGui::SameLine();
    ImGui::TextUnformatted(measurement_text(measure_points(measure.points), measure.points.size()).c_str());
}

// In the order they give way: their index in ToolbarWidths::movable.
enum MovableGroup {
    MOVABLE_FLY_PRESETS,
    MOVABLE_SNAPPING,
    MOVABLE_COUNT
};
static bool in_bar(const ToolbarLayout& layout, MovableGroup group) {
    return layout.moved <= group;
}
static ToolbarWidths toolbar_widths(const ToolbarUi& measured) {
    ToolbarWidths widths;
    widths.kept = measured.tools + measured.flySpeed;
    widths.movable.resize(MOVABLE_COUNT);
    widths.movable[MOVABLE_FLY_PRESETS] = measured.flyPresets;
    widths.movable[MOVABLE_SNAPPING] = measured.snapping;
    for (int form = 0; form < kPlayFormCount; form++)
        widths.play[form] = play_button_width((PlayForm)form);
    widths.overflow = theme::icon_button_width();
    widths.gap = theme::px(kGroupGap);
    return widths;
}
// Each group's width as drawn (with the separator before it) is kept for the next frame's layout.
static void toolbar_groups(CommandContext& context, const ToolbarLayout& layout, ToolbarUi& measured) {
    float start = ImGui::GetCursorScreenPos().x;
    toolbar_tools(context);
    toolbar_separator();
    command_button(context, "view.content_drawer", ICON_LC_PANEL_BOTTOM_OPEN);
    measured.tools = ImGui::GetItemRectMax().x - start;
    if (in_bar(layout, MOVABLE_SNAPPING)) {
        start = ImGui::GetItemRectMax().x;
        toolbar_separator();
        toolbar_snapping(context.editor.tools);
        measured.snapping = ImGui::GetItemRectMax().x - start;
    }
    start = ImGui::GetItemRectMax().x;
    toolbar_separator();
    toolbar_fly_speed(context.renderer.cam);
    measured.flySpeed = ImGui::GetItemRectMax().x - start;
    if (in_bar(layout, MOVABLE_FLY_PRESETS)) {
        start = ImGui::GetItemRectMax().x;
        toolbar_fly_presets(context.renderer.cam);
        measured.flyPresets = ImGui::GetItemRectMax().x - start;
    }
    toolbar_measure(context.editor);
}
static void toolbar_overflow(CommandContext& context, const ToolbarLayout& layout) {
    const char* popup = "toolbar overflow";
    if (theme::icon_button(popup, "\xC2\xBB", ImGui::IsPopupOpen(popup)))
        ImGui::OpenPopup(popup);
    ImGui::SetItemTooltip("the toolbar's groups that do not fit");
    ImGui::SetNextWindowPos(ImGui::GetItemRectMax(), ImGuiCond_Appearing, {1, 0});
    if (!ImGui::BeginPopup(popup))
        return;
    if (!in_bar(layout, MOVABLE_SNAPPING))
        toolbar_snapping(context.editor.tools);
    if (!in_bar(layout, MOVABLE_FLY_PRESETS)) {
        toolbar_label("FLY");
        toolbar_fly_presets(context.renderer.cam);
    }
    ImGui::EndPopup();
}
static void toolbar_contents(CommandContext& context, float contentRight) {
    ToolbarUi& measured = context.ui.toolbar;
    float scale = context.ui.theme.scale;
    if (measured.scale != scale)
        measured = ToolbarUi{scale};  // widths measured at another scale no longer hold
    ImVec2 start = ImGui::GetCursorScreenPos();
    ToolbarLayout layout = fit_toolbar(toolbar_widths(measured), contentRight - start.x);
    float gap = theme::px(kGroupGap);
    float playX = contentRight - play_button_width(layout.playForm);
    float overflowX = playX - gap - theme::icon_button_width();
    float groupsRight = (layout.moved > 0 ? overflowX : playX) - gap;
    ImVec2 window = ImGui::GetWindowPos();
    ImGui::PushClipRect(window, {groupsRight, window.y + ImGui::GetWindowHeight()}, true);
    toolbar_groups(context, layout, measured);
    ImGui::PopClipRect();
    if (layout.moved > 0) {
        ImGui::SetCursorScreenPos({overflowX, start.y});
        toolbar_overflow(context, layout);
    }
    ImGui::SetCursorScreenPos({playX, start.y});
    ui_play_button(context, layout.playForm);
}
// Drawn before the dock space, which starts below it.
void ui_toolbar(Editor& editor, Renderer& renderer, UiState& ui) {
    const ImGuiStyle& style = ImGui::GetStyle();
    float height = ImGui::GetFrameHeight() + 2 * style.FramePadding.y + 4;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::vec(theme::BG_BASE));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {style.WindowPadding.x, (height - ImGui::GetFrameHeight()) / 2});
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginViewportSideBar("##toolbar", ImGui::GetMainViewport(), ImGuiDir_Up, height, flags)) {
        ImVec2 position = ImGui::GetWindowPos();
        float right = position.x + ImGui::GetWindowWidth();
        float bottom = position.y + height - 1;
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddLine(position, {right, position.y}, theme::col(theme::LINE_SEAM));
        drawList->AddLine({position.x, bottom}, {right, bottom}, theme::col(theme::LINE_SHADOW));
        CommandContext context{editor, renderer, ui};
        toolbar_contents(context, right - style.WindowPadding.x);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}
