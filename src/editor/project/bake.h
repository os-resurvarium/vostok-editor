#pragma once
#include "core/common.h"
#include "app/tasks.h"

// The Bake window's button for a refusal: it opens the place of the fix.
enum class BakeFix {
    None,
    GameFolders,
    OpenProject,
    ShowLog,
    Preferences
};
// Why Bake (or Bake and play) cannot start, in plain words; an empty reason: it can. play: asked for Bake and play.
struct BakeRefusal {
    std::string reason;
    BakeFix fix = BakeFix::None;
    bool play = false;
};
// What decides whether a bake can start; runningTool: the name of the tool that runs (empty: none).
struct BakeFacts {
    bool gameOpen = false, mapOpen = false, bakeTool = false, playTool = false, pythonFound = false;
    std::string runningTool, python;
};
BakeFacts bake_facts(const Editor& editor);
BakeRefusal bake_refusal(const BakeFacts& facts, bool play);

bool play_available(const Settings& settings);
void request_bake(Editor& editor, UiState& ui, bool thenPlay = false);
void request_play(Editor& editor, UiState& ui);
bool test_copy_marked(const std::string& dir);
std::string test_copy_problem(const std::string& game, const std::string& dir);
bool test_copy_has_files(const std::string& dir);
std::string write_test_copy_marker(const std::string& dir);
void start_bake(Editor& editor, UiState& ui);
bool run_bake(Editor& editor, const std::string& map);
void run_play_test(Editor& editor, const std::string& map, const std::string& extra = "");
bool bake_running(const Editor& editor);
bool play_running(const Editor& editor);
void cancel_bake(Editor& editor);
void stop_play_test(Editor& editor);
std::optional<Task> bake_or_play_task(const Editor& editor);

extern const char* const kTestCopyMarker;
