#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "tools/edit_tools.h"
#include "ui/task_widgets.h"
#include <imgui_internal.h>

static const char* const kViewHint =
    "RMB+mouse look \xC2\xB7 WASD/QE fly (Shift fast) \xC2\xB7 click select, Ctrl+click "
    "add, Ctrl+drag box \xC2\xB7 drag selected moves (Shift height, Alt turn)";
// Pixels at 100 %.
static constexpr float kGap = 16;
static constexpr float kSmallGap = 4;
// Pixels at 100 %.
static constexpr float kBarWidth = 90;
static constexpr float kBarHeight = 6;
static constexpr float kBarTextGap = 6;  // between a task's bar and its text
static constexpr float kTaskTextWidth = 190;
static constexpr int kShownTasks = 2;
static const char* const kTaskPopup = "##tasks";
// The task list: its text width in font sizes, its tallest share of the work area, and its gap (pixels at 100 %) to
// the window's edges.
static constexpr float kTaskListLetters = 28;
static constexpr float kTaskListMostHeight = 0.7f;
static constexpr float kTaskListMargin = 8;

static void lamp(theme::Token colour) {
    float size = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImVec2 centre{at.x + size / 2, at.y + size / 2};
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddCircleFilled(centre, size * 0.45f, theme::col(colour, 0.15f));
    drawList->AddCircleFilled(centre, size * 0.32f, theme::col(colour, 0.25f));
    drawList->AddCircleFilled(centre, size * 0.2f, theme::col(colour));
    ImGui::Dummy({size, size});
}

// Autosaving is the quiet indicator: autosaves show no task in the bar.
static const char* saved_word(const Editor& editor, const std::vector<Task>& tasks) {
    for (const Task& task : tasks)
        if (task.kind == "autosave" && task.state == TaskState::Running)
            return "autosaving";
    return editor.project.dirty ? "unsaved" : "saved";
}
static float status_right_width(const Editor& editor) {
    ImGui::PushFont(theme::font(theme::FONT_MONO));
    float width = kDeveloperFeatures ? ImGui::CalcTextSize("0000.0 ms").x + theme::px(kGap) : 0;
    if (!editor.selSet.empty())
        width += ImGui::CalcTextSize("00000 selected").x + theme::px(kGap);
    ImGui::PopFont();
    if (editor.project.loaded)
        width += theme::px(kGap + kSmallGap) + ImGui::GetTextLineHeight() + ImGui::CalcTextSize("autosaving").x;
    return width;
}
static void status_right(const Editor& editor, const std::vector<Task>& tasks, float left, float top) {
    // Headless pictures must repeat: their clock is stopped, so they show no frame time.
    float milliseconds = editor.settings.headless ? 0 : 1000 / std::max(ImGui::GetIO().Framerate, 1.f);
    ImGui::SetCursorScreenPos({left, top});
    ImGui::PushFont(theme::font(theme::FONT_MONO));
    if (kDeveloperFeatures) {
        ImGui::Text("%.1f ms", milliseconds);
        ImGui::SameLine(0, theme::px(kGap));
    }
    if (!editor.selSet.empty()) {
        ImGui::Text("%d selected", (int)editor.selSet.size());
        ImGui::SameLine(0, theme::px(kGap));
    }
    ImGui::PopFont();
    if (editor.project.loaded) {
        const char* word = saved_word(editor, tasks);
        lamp(word[0] == 'u' ? theme::WARN : word[0] == 'a' ? theme::ACCENT : theme::OK);
        ImGui::SameLine(0, theme::px(kSmallGap));
        ImGui::TextUnformatted(word);
    }
}
// Cut with "..." where the task area begins.
static void status_hint(const Editor& editor, const UiState& ui, ImVec2 start, float right) {
    const char* hint = tool_hint(editor.tools);
    int palette = find_command(ui.commands, "help.palette");
    std::string key = palette >= 0 ? chord_text(ui.commands.keys[palette]) : std::string();
    char text[400];
    snprintf(text, sizeof text, "%s   \xC2\xB7   %s command palette", hint ? hint : kViewHint, key.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::TEXT_2));
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), start, {right, start.y + ImGui::GetTextLineHeight()}, right,
                              right, text, nullptr, nullptr);
    ImGui::PopStyleColor();
}

// Quiet tasks (thumbnails, waveforms, autosaves) show where they started; newest first.
static std::vector<const Task*> shown_tasks(const std::vector<Task>& tasks) {
    std::vector<const Task*> shown;
    for (auto at = tasks.rbegin(); at != tasks.rend() && (int)shown.size() < kShownTasks; ++at)
        if (at->state == TaskState::Running && !at->quiet)
            shown.push_back(&*at);
    return shown;
}
static int failure_count(const std::vector<Task>& tasks) {
    return (int)std::count_if(tasks.begin(), tasks.end(),
                              [](const Task& task) { return task.state == TaskState::Failed; });
}
static float task_area_width(const std::vector<const Task*>& shown) {
    float line = ImGui::GetTextLineHeight();
    float taskWidth = line + theme::px(kSmallGap + kBarWidth + kBarTextGap + kTaskTextWidth + kGap);
    return shown.size() * taskWidth + line + theme::px(kSmallGap) + ImGui::CalcTextSize("00").x;
}
static void status_task(const Task& task, float top) {
    float line = ImGui::GetTextLineHeight();
    ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddText({at.x, top}, theme::col(theme::ACCENT), task_icon(task));
    float barWidth = theme::px(kBarWidth), barHeight = theme::px(kBarHeight), textWidth = theme::px(kTaskTextWidth);
    ImGui::SetCursorScreenPos({at.x + line + theme::px(kSmallGap), top + (line - barHeight) / 2});
    theme::progress_bar(task_fraction(task), {barWidth, barHeight});
    float textX = at.x + line + theme::px(kSmallGap) + barWidth + theme::px(kBarTextGap);
    std::string text = task.name + ": " + task_stage_text(task);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::TEXT_2));
    ImGui::RenderTextEllipsis(drawList, {textX, top}, {textX + textWidth, top + line}, textX + textWidth,
                              textX + textWidth, text.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos({textX + textWidth + theme::px(kGap), top});
}
// A click anywhere on it opens the task list; while the list is open, a click on it closes the list (ImGui closes a
// popup on any click outside it, and the button does not take that click).
static void status_tasks(UiState& ui, const std::vector<Task>& tasks, float left, float top, float width) {
    std::vector<const Task*> shown = shown_tasks(tasks);
    ImGui::SetCursorScreenPos({left, top});
    if (ImGui::InvisibleButton("##task area", {width, ImGui::GetTextLineHeight()}))
        ui.openTaskList = true;
    bool hovered = ImGui::IsItemHovered();
    ImGui::SetItemTooltip("Tasks: what runs, details, Cancel and Stop, and the last results");
    ImGui::SetCursorScreenPos({left, top});
    for (const Task* task : shown)
        status_task(*task, top);
    ImVec2 at = ImGui::GetCursorScreenPos();
    int failures = failure_count(tasks);
    theme::Token colour = failures ? theme::ERROR_TEXT : hovered || !shown.empty() ? theme::TEXT_1 : theme::TEXT_3;
    ImGui::GetWindowDrawList()->AddText({at.x, top}, theme::col(colour), ICON_LC_LIST_CHECKS);
    if (failures)
        ImGui::GetWindowDrawList()->AddText({at.x + ImGui::GetTextLineHeight() + theme::px(kSmallGap), top},
                                            theme::col(colour), std::to_string(failures).c_str());
}
// Above the task button with its right edge on the button's, at a fixed width, kept inside the editor window. ImGui
// keeps it open until a click outside it or Escape (ui_shortcuts).
static void task_popover(Editor& editor, UiState& ui, const std::vector<Task>& tasks, float buttonRight, float bottom) {
    if (ui.openTaskList)
        ImGui::OpenPopup(kTaskPopup);
    ui.openTaskList = false;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    float margin = theme::px(kTaskListMargin);
    float padding = ImGui::GetStyle().WindowPadding.x;
    float width = std::min(ImGui::GetFontSize() * kTaskListLetters + 2 * padding, viewport->Size.x - 2 * margin);
    float right = std::min(buttonRight, viewport->Pos.x + viewport->Size.x - margin);
    right = std::max(right, viewport->Pos.x + margin + width);
    ImGui::SetNextWindowPos({right, bottom}, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowSizeConstraints({width, 0}, {width, viewport->WorkSize.y * kTaskListMostHeight});
    if (!ImGui::BeginPopup(kTaskPopup))
        return;
    ui_task_list(editor, tasks, ImGui::GetContentRegionAvail().x);
    ImGui::EndPopup();
}

// Drawn before the dock space, which ends above it.
void ui_status_bar(Editor& editor, UiState& ui) {
    const ImGuiStyle& style = ImGui::GetStyle();
    float height = ImGui::GetTextLineHeight() + 2 * style.FramePadding.y + 2;
    std::vector<Task> tasks = task_snapshot(editor.tasks);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::vec(theme::BG_BASE));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {style.WindowPadding.x, 0});
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(), ImGuiDir_Down, height, flags)) {
        ImVec2 position = ImGui::GetWindowPos();
        ImVec2 size = ImGui::GetWindowSize();
        ImGui::GetWindowDrawList()->AddLine(position, {position.x + size.x, position.y}, theme::col(theme::LINE_SEAM));
        ImVec2 start{position.x + style.WindowPadding.x, position.y + (height - ImGui::GetTextLineHeight()) / 2};
        float right = position.x + size.x - style.WindowPadding.x - status_right_width(editor);
        float tasksWidth = task_area_width(shown_tasks(tasks));
        float tasksLeft = right - theme::px(kGap) - tasksWidth;
        status_hint(editor, ui, start, tasksLeft - theme::px(kGap));
        status_tasks(ui, tasks, tasksLeft, start.y, tasksWidth);
        status_right(editor, tasks, right, start.y);
        task_popover(editor, ui, tasks, tasksLeft + tasksWidth, position.y - theme::px(kSmallGap));
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}
