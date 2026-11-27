#include "project/bake.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/settings.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "ui/ui.h"

static std::string bake_blocker(const Settings& settings) {
    if (settings.wsOpen < 0)
        return "no game folder open";
    const Workspace& workspace = settings.workspaces[settings.wsOpen];
    if (ws_is047(workspace) || !tools_full(settings))
        return "";
    if (workspace.reference.empty())
        return "Bake applies 0.47's colour grading: set a 0.47 reference folder in File > Game folders";
    return "";
}

// A folder with this marker is a test copy the user agreed to let Bake overwrite.
const char* const kTestCopyMarker = "VOSTOK_TEST_COPY.txt";
bool test_copy_marked(const std::string& dir) {
    std::error_code ec;
    return !dir.empty() && fs::exists(fs::u8path(dir) / kTestCopyMarker, ec);
}
bool test_copy_has_files(const std::string& dir) {
    std::error_code ec;
    fs::path folder = fs::u8path(dir);
    return !dir.empty() && fs::exists(folder, ec) && fs::is_directory(folder, ec) && !fs::is_empty(folder, ec);
}
std::string test_copy_problem(const std::string& game, const std::string& dir) {
    if (dir.empty())
        return "choose a folder for the test copy";
    std::error_code ec;
    fs::path target = fs::weakly_canonical(fs::u8path(dir), ec),
             gameFolder = fs::weakly_canonical(fs::u8path(game), ec);
    // Compare lower-case paths ending in a backslash, so a prefix test means "inside".
    auto lowerPath = [](const fs::path& path) {
        std::wstring text = path.wstring();
        for (auto& character : text)
            character = towlower(character);
        while (!text.empty() && (text.back() == L'\\' || text.back() == L'/'))
            text.pop_back();
        return text + L"\\";
    };
    std::wstring targetText = lowerPath(target), gameText = lowerPath(gameFolder),
                 gameParentText = lowerPath(gameFolder.parent_path());
    // Refuse anything inside the folder that holds the game, and any folder around the game.
    if (targetText.rfind(gameParentText, 0) == 0 || gameText.rfind(targetText, 0) == 0)
        return "this is your game folder (or a folder around it): Bake must never write there";
    if (fs::exists(target / "resources.00.db", ec) || fs::exists(target / "game" / "resources.00.db", ec)) {
        if (!test_copy_marked(dir))
            return "this folder holds a game installation that Bake did not make: it would be overwritten. Choose a "
                   "new, empty folder";
    }
    return "";
}
bool write_test_copy_marker(const std::string& dir) {
    std::error_code ec;
    fs::path folder = fs::u8path(dir);
    fs::create_directories(folder, ec);
    FILE* file = _wfopen((folder / kTestCopyMarker).c_str(), L"wb");
    if (!file)
        return false;
    fputs("This folder is a test copy made by Vostok Editor (Bake). Its files are replaced on every bake.\r\n"
          "Do not run updaters or repair tools here: the resources archives may be links to the original "
          "game's files,\r\n"
          "and changing them here would change the original game too.\r\n",
          file);
    fclose(file);
    return true;
}

bool play_available(const Settings& settings) {
    std::error_code ec;
    return settings.wsOpen >= 0 && fs::exists(settings.root / "tools" / "playtest.py", ec);
}
bool bake_running(const Editor& editor) {
    return task_running(editor.tasks, "bake");
}
bool play_running(const Editor& editor) {
    return task_running(editor.tasks, "play");
}
std::optional<Task> bake_or_play_task(const Editor& editor) {
    std::optional<Task> bake = task_latest(editor.tasks, "bake"), play = task_latest(editor.tasks, "play");
    if (!bake || !play)
        return bake ? bake : play;
    if ((bake->state == TaskState::Running) != (play->state == TaskState::Running))
        return bake->state == TaskState::Running ? bake : play;
    return bake->id > play->id ? bake : play;
}

void run_play_test(Editor& editor, const std::string& map, const std::string& extra) {
    run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, "playtest " + map + extra, "play", "Play " + map,
            [&editor](int exitCode) {
                editor.log.status = exitCode == 0 ? "play test ended"
                                    : exitCode == kExitCancelled
                                        ? "play test stopped"
                                        : "play test failed: the Bake / Play button has details";
            });
    if (editor.jobs.running)
        editor.log.status = "play test starting: close the game or press Stop to end it";
}
static std::string bake_ended_status(Editor& editor, int exitCode) {
    if (exitCode == kExitCancelled)
        return "bake cancelled: the test copy is as it was";
    if (exitCode != 0)
        return "bake failed: the Bake / Play button has details";
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    if (ws_is047(workspace) || !tools_full(editor.settings))
        return "bake done: Play starts the test copy";
    return "bake done: Play starts the test copy (or " + workspace.install + "\\play_047look.bat)";
}
void run_bake(Editor& editor, const std::string& map, const std::string& extra) {
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    std::string args = "bake " + map + " -- --quick --stdin-control " + workspace.bakeArgs + extra;
    run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, args, "bake", "Bake " + map,
            [&editor, map](int exitCode) {
                editor.log.status = bake_ended_status(editor, exitCode);
                bool play = exitCode == 0 && editor.playAfterBake;
                editor.playAfterBake = false;
                if (play)
                    run_play_test(editor, map);
            });
}
void start_bake(Editor& editor) {
    if (save_project(editor))
        run_bake(editor, editor.project.name);
}
void request_bake(Editor& editor, UiState& ui, bool thenPlay) {
    editor.playAfterBake = thenPlay;
    std::string blocker = bake_blocker(editor.settings);
    if (!blocker.empty()) {
        editor.log.status = blocker;
        return;
    }
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    if (test_copy_marked(workspace.install) && test_copy_problem(workspace.game, workspace.install).empty()) {
        start_bake(editor);
        return;
    }
    ui.bakeDir = workspace.install;
    ui.bakeAgree = false;
    ui.showBake = true;
    ui.bakeSetup = true;
    if (ui.bakeDir.empty()) {
        fs::path top = fs::u8path(workspace.game).parent_path();
        ui.bakeDir = (top.parent_path() / fs::u8path(top.filename().u8string() + " - Vostok test copy")).u8string();
    }
}
void request_play(Editor& editor, UiState& ui) {
    if (!play_available(editor.settings)) {
        editor.log.status = "the local play test needs playtest.py in the tools folder";
        return;
    }
    if (!editor.settings.playIntroSeen) {
        ui.showPlayIntro = true;
        return;
    }
    request_bake(editor, ui, true);
}
void cancel_bake(Editor& editor) {
    editor.playAfterBake = false;
    if (bake_running(editor)) {
        stop_job(editor.jobs, editor.tasks, "cancel");
        editor.log.status = "cancelling the bake ...";
    }
}
void stop_play_test(Editor& editor) {
    if (play_running(editor)) {
        stop_job(editor.jobs, editor.tasks, "stop");
        editor.log.status = "stopping the play test ...";
    }
}
