#include "project/bake.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/settings.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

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
// Empty when written, else why not (the system's words).
std::string write_test_copy_marker(const std::string& dir) {
    std::error_code ec;
    fs::path folder = fs::u8path(dir);
    fs::create_directories(folder, ec);
    FILE* file = _wfopen((folder / kTestCopyMarker).c_str(), L"wb");
    if (!file)
        return narrow(_wcserror(errno));
    fputs("This folder is a test copy made by Vostok Editor (Bake). Its files are replaced on every bake.\r\n"
          "Do not run updaters or repair tools here: the resources archives may be links to the original "
          "game's files,\r\n"
          "and changing them here would change the original game too.\r\n",
          file);
    fclose(file);
    return "";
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
static std::string bake_ended_status(int exitCode) {
    if (exitCode == kExitCancelled)
        return "bake cancelled: the test copy is as it was";
    if (exitCode != 0)
        return "bake failed: the Bake / Play button has details";
    return "bake done: Play starts the test copy";
}
bool run_bake(Editor& editor, const std::string& map) {
    return run_cli(editor.settings, editor.log, editor.jobs, editor.tasks, "bake " + map, "bake", "Bake " + map,
                   [&editor, map](int exitCode) {
                       editor.log.status = bake_ended_status(exitCode);
                       bool play = exitCode == 0 && editor.playAfterBake;
                       editor.playAfterBake = false;
                       if (play)
                           run_play_test(editor, map);
                   });
}

// The command's program: the setting itself when it names a file, else its first word (or quoted part) looked up
// as Windows looks up a program (the editor's folder, the system folders, PATH).
bool python_found(const std::string& command) {
    std::error_code ec;
    if (command.empty())
        return false;
    if (fs::exists(fs::u8path(command), ec))
        return true;
    std::string program =
        command[0] == '"' ? command.substr(1, command.find('"', 1) - 1) : command.substr(0, command.find(' '));
    wchar_t found[MAX_PATH];
    return !program.empty() && SearchPathW(nullptr, fs::u8path(program).c_str(), L".exe", MAX_PATH, found, nullptr) > 0;
}
BakeFacts bake_facts(const Editor& editor) {
    const Settings& settings = editor.settings;
    BakeFacts facts;
    facts.gameOpen = settings.wsOpen >= 0;
    facts.mapOpen = editor.project.loaded;
    if (editor.jobs.running) {
        std::optional<Task> running = task_find(editor.tasks, editor.jobs.task);
        facts.runningTool = running ? running->name : "a tool";
    }
    std::error_code ec;
    facts.bakeTool = fs::exists(settings.root / "tools" / "bake.py", ec);
    facts.playTool = fs::exists(settings.root / "tools" / "playtest.py", ec);
    facts.python = settings.python;
    facts.pythonFound = python_found(settings.python);
    return facts;
}
// In the order a user fixes them: a game folder, a map, a free tool slot, the tools, Python.
BakeRefusal bake_refusal(const BakeFacts& facts, bool play) {
    if (!facts.gameOpen)
        return {"No game folder is open. Open the game whose map you want to bake in Game folders.",
                BakeFix::GameFolders};
    if (!facts.mapOpen)
        return {"No map is open. Bake builds the saved edits of the open map: open one first.", BakeFix::OpenProject};
    if (!facts.runningTool.empty())
        return {"Another tool is still running (" + facts.runningTool + "). Bake can start when it has finished.",
                BakeFix::ShowLog};
    if (!facts.bakeTool)
        return {"The bake tool (tools\\bake.py) was not found next to the editor. In Game folders, name the folder "
                "that holds the editor's tools folder.",
                BakeFix::GameFolders};
    if (play && !facts.playTool)
        return {"The play test tool (tools\\playtest.py) is missing from the tools folder. Bake alone (F7) still "
                "works.",
                BakeFix::GameFolders};
    if (!facts.pythonFound)
        return {"Python was not found (the Python command is \"" + facts.python +
                    "\"). Bake runs on Python 3.10 or newer: install it, or set the Python command in Game folders.",
                BakeFix::GameFolders};
    return {};
}
// True when Bake (or Bake and play) cannot start: the Bake window then shows why, with a button to the fix.
static bool refuse(UiState& ui, BakeRefusal refusal) {
    ui.bakeRefusal = std::move(refusal);
    if (ui.bakeRefusal.reason.empty())
        return false;
    show_window(ui.showBake, kBakeTitle);
    ui.bakeSetup = false;
    return true;
}

void start_bake(Editor& editor, UiState& ui) {
    if (!save_project(editor)) {
        editor.playAfterBake = false;
        refuse(ui, {"The map could not be saved, so Bake has nothing new to build: " + editor.log.status,
                    BakeFix::ShowLog});
        return;
    }
    int lastTask = editor.jobs.task;
    if (run_bake(editor, editor.project.name))
        return;
    editor.playAfterBake = false;
    // A tool that did not start: the Bake window shows its failed task, or the reason when it never got one.
    if (editor.jobs.task == lastTask) {
        refuse(ui, {"Bake could not start: " + editor.log.status, BakeFix::ShowLog});
        return;
    }
    show_window(ui.showBake, kBakeTitle);
    ui.bakeSetup = false;
}
void request_bake(Editor& editor, UiState& ui, bool thenPlay) {
    editor.playAfterBake = false;
    if (refuse(ui, bake_refusal(bake_facts(editor), thenPlay)))
        return;
    editor.playAfterBake = thenPlay;
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    if (test_copy_marked(workspace.install) && test_copy_problem(workspace.game, workspace.install).empty()) {
        start_bake(editor, ui);
        return;
    }
    ui.bakeDir = workspace.install;
    ui.bakeAgree = false;
    show_window(ui.showBake, kBakeTitle);
    ui.bakeSetup = true;
    if (ui.bakeDir.empty()) {
        fs::path top = fs::u8path(workspace.game).parent_path();
        ui.bakeDir = (top.parent_path() / fs::u8path(top.filename().u8string() + " - Vostok test copy")).u8string();
    }
}
void request_play(Editor& editor, UiState& ui) {
    if (refuse(ui, bake_refusal(bake_facts(editor), true)))
        return;
    if (!editor.settings.playIntroSeen) {
        show_window(ui.showPlayIntro, kPlayIntroTitle);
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
