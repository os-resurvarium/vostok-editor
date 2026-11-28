// They draw a copy of the task (app/tasks.h), taken once a frame.
#pragma once
#include "core/common.h"
#include "app/tasks.h"

std::string task_stage_text(const Task& task);
std::string task_result_text(const Task& task, bool showTimes);
const char* task_icon(const Task& task);
void ui_task_bar(const Task& task, float width, bool showTimes);
void ui_task_failure(const Task& task);
void ui_task_stages(const Task& task);
bool ui_task_list(Editor& editor, const std::vector<Task>& tasks, float width);
