#pragma once
#include "core/common.h"
#include "app/tasks.h"

bool play_available(const Settings& settings);
void request_bake(Editor& editor, UiState& ui, bool thenPlay = false);
void request_play(Editor& editor, UiState& ui);
bool test_copy_marked(const std::string& dir);
std::string test_copy_problem(const std::string& game, const std::string& dir);
bool test_copy_has_files(const std::string& dir);
bool write_test_copy_marker(const std::string& dir);
void start_bake(Editor& editor);
void run_bake(Editor& editor, const std::string& map, const std::string& extra = "");
void run_play_test(Editor& editor, const std::string& map, const std::string& extra = "");
bool bake_running(const Editor& editor);
bool play_running(const Editor& editor);
void cancel_bake(Editor& editor);
void stop_play_test(Editor& editor);
std::optional<Task> bake_or_play_task(const Editor& editor);

extern const char* const kTestCopyMarker;
