// Colours come from the theme's tokens only.
#include "ui/task_widgets.h"
#include "app/editor.h"
#include "project/bake.h"
#include "ui/theme.h"
#include <imgui_internal.h>  // RenderTextEllipsis: text cut with "..." at a width

static std::string capitalised(std::string text) {
    if (!text.empty())
        text[0] = (char)toupper((unsigned char)text[0]);
    return text;
}
static std::string megabytes(int64_t bytes) {
    char text[32];
    snprintf(text, sizeof text, "%.1f", (double)bytes / 1048576.0);
    return text;
}

std::string task_stage_text(const Task& task) {
    std::string text = capitalised(task.stage);
    if (task.stageIndex > 0 && task.stageCount > 0)
        text += " (" + std::to_string(task.stageIndex) + "/" + std::to_string(task.stageCount) + ")";
    if (!task.step.empty())
        text += " \xC2\xB7 " + task.step;
    return text;
}
// No time when the picture must repeat (headless runs).
std::string task_result_text(const Task& task, bool showTimes) {
    char time[48] = "";
    double end = task.state == TaskState::Running ? task_clock() : task.ended;
    if (showTimes)
        snprintf(time, sizeof time, " (%.1f s)", end - task.started);
    switch (task.state) {
        case TaskState::Running:
            return task.cancelRequested ? std::string(task.kind == "play" ? "stopping" : "cancelling") + time
                                        : std::string("running") + time;
        case TaskState::Done:
            return std::string("done") + time;
        case TaskState::Cancelled:
            return std::string(task.kind == "play" ? "stopped" : "cancelled: nothing was changed") + time;
        default:
            return "failed: " + (task.reason.empty() ? std::string("see the log") : task.reason);
    }
}
const char* task_icon(const Task& task) {
    switch (task.state) {
        case TaskState::Done:
            return ICON_LC_CIRCLE_CHECK;
        case TaskState::Failed:
            return ICON_LC_CIRCLE_X;
        case TaskState::Cancelled:
            return ICON_LC_BAN;
        default:
            return task.kind == "bake"       ? ICON_LC_HAMMER
                   : task.kind == "play"     ? ICON_LC_PLAY
                   : task.kind == "autosave" ? ICON_LC_SAVE
                   : task.kind == "tool"     ? ICON_LC_SCROLL_TEXT
                                             : ICON_LC_LIBRARY;
    }
}
static theme::Token state_colour(const Task& task) {
    switch (task.state) {
        case TaskState::Done:
            return theme::OK;
        case TaskState::Failed:
            return theme::ERROR_TEXT;
        case TaskState::Cancelled:
            return theme::TEXT_3;
        default:
            return theme::ACCENT;
    }
}

void ui_task_bar(const Task& task, float width, bool showTimes) {
    float fraction = task_fraction(task);
    char percent[16] = "";
    if (fraction >= 0)
        snprintf(percent, sizeof percent, "%d %%", (int)(fraction * 100));
    theme::progress_bar(fraction, {width, ImGui::GetTextLineHeight() + 2}, percent);
    std::string bytes;
    if (task.bytesTotal > 0)
        bytes = megabytes(task.bytesDone) + " of " + megabytes(task.bytesTotal) + " MB";
    else if (showTimes) {
        char seconds[32];
        snprintf(seconds, sizeof seconds, "%.1f s", task_clock() - task.started);
        bytes = seconds;
    }
    ImGui::PushFont(theme::font(theme::FONT_MONO));
    float bytesWidth = bytes.empty() ? 0 : ImGui::CalcTextSize(bytes.c_str()).x + theme::px(8);
    ImGui::PopFont();
    ImVec2 at = ImGui::GetCursorScreenPos();
    float right = at.x + width - bytesWidth;
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::TEXT_2));
    std::string stage = task_stage_text(task);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at, {right, at.y + ImGui::GetTextLineHeight()}, right, right,
                              stage.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    if (!bytes.empty()) {
        ImGui::PushFont(theme::font(theme::FONT_MONO));
        ImGui::GetWindowDrawList()->AddText({right + theme::px(8), at.y}, theme::col(theme::TEXT_3), bytes.c_str());
        ImGui::PopFont();
    }
    ImGui::Dummy({width, ImGui::GetTextLineHeight()});
}
// Shown under the task's name or stages, which say where it failed.
void ui_task_failure(const Task& task) {
    const char* reason = task.reason.empty() ? "the tool stopped without saying why: see the log" : task.reason.c_str();
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::ERROR_TEXT));
    ImGui::TextWrapped("%s", reason);
    ImGui::PopStyleColor();
    if (!task.file.empty()) {
        ImGui::TextDisabled("File:");
        ImGui::SameLine();
        ImGui::PushFont(theme::font(theme::FONT_MONO));
        ImGui::TextWrapped("%s", task.file.c_str());
        ImGui::PopFont();
    }
    if (!task.fix.empty()) {
        ImGui::TextDisabled("What to do:");
        ImGui::SameLine();
        ImGui::TextWrapped("%s", task.fix.c_str());
    }
}
void ui_task_stages(const Task& task) {
    for (const std::string& stage : task.stagesDone) {
        ImGui::TextColored(theme::vec(theme::OK), "%s", ICON_LC_CIRCLE_CHECK);
        ImGui::SameLine();
        ImGui::TextUnformatted(capitalised(stage).c_str());
    }
    if (task.state == TaskState::Running || task.state == TaskState::Failed) {
        ImGui::TextColored(theme::vec(state_colour(task)), "%s",
                           task.state == TaskState::Failed ? ICON_LC_CIRCLE_X : ICON_LC_PLAY);
        ImGui::SameLine();
        ImGui::TextUnformatted(capitalised(task.stage).c_str());
    }
    int later = task.stageCount - task.stageIndex;
    if (task.state == TaskState::Running && task.stageIndex > 0 && later > 0)
        ImGui::TextDisabled("     %d more stage%s", later, later == 1 ? "" : "s");
}

static void cancel_task(Editor& editor, const Task& task) {
    if (task.kind == "bake")
        cancel_bake(editor);
    else if (task.kind == "play")
        stop_play_test(editor);
}
// Right-aligned in the row from where it starts: the row's buttons never widen a self-sizing list.
static void same_line_right(float rowLeft, float rowWidth, const char* label) {
    float buttonWidth = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
    ImGui::SameLine(rowLeft + rowWidth - buttonWidth);
}
// True when a button was used.
static bool task_row(Editor& editor, const Task& task, float width) {
    bool used = false;
    float rowLeft = ImGui::GetCursorPosX();
    ImGui::PushID(task.id);
    ImGui::TextColored(theme::vec(state_colour(task)), "%s", task_icon(task));
    ImGui::SameLine();
    ImGui::PushFont(theme::font(theme::FONT_BOLD));
    ImGui::TextUnformatted(task.name.c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    bool showTimes = !editor.settings.headless;
    ImGui::TextDisabled("%s", task.state == TaskState::Failed ? "failed" : task_result_text(task, showTimes).c_str());
    if (task.state == TaskState::Running && task.cancellable && !task.cancelRequested) {
        const char* label = task.kind == "play" ? "Stop" : "Cancel";
        same_line_right(rowLeft, width, label);
        if (ImGui::SmallButton(label)) {
            cancel_task(editor, task);
            used = true;
        }
    } else if (task.state != TaskState::Running) {
        same_line_right(rowLeft, width, ICON_LC_X);
        if (ImGui::SmallButton(ICON_LC_X)) {
            task_dismiss(editor.tasks, task.id);
            used = true;
        }
        ImGui::SetItemTooltip("Remove from the list");
    }
    if (task.state == TaskState::Running)
        ui_task_bar(task, width, showTimes);
    if (task.state == TaskState::Failed)
        ui_task_failure(task);
    ImGui::PopID();
    return used;
}
// Running tasks first, then the last results, newest first; everything within width (pixels from the cursor), so the
// list's size never feeds back into itself. True when a button was used.
bool ui_task_list(Editor& editor, const std::vector<Task>& tasks, float width) {
    bool used = false;
    int shown = 0;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    theme::section_header("Running");
    for (const Task& task : tasks)
        if (task.state == TaskState::Running) {
            used |= task_row(editor, task, width);
            shown++;
        }
    if (shown == 0)
        ImGui::TextDisabled("Nothing runs now.");
    theme::section_header("Last results");
    shown = 0;
    for (auto at = tasks.rbegin(); at != tasks.rend(); ++at)
        if (at->state != TaskState::Running) {
            used |= task_row(editor, *at, width);
            shown++;
        }
    if (shown == 0)
        ImGui::TextDisabled("No results yet.");
    ImGui::PopTextWrapPos();
    return used;
}
