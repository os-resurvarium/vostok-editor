// Headless --bake-test: Bake and play test on a fake game; the real game never runs, the servers use free ports.
#include "app/editor.h"
#include "cli/cli.h"
#include "core/log.h"
#include "core/settings.h"
#include "project/bake.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "render/capture.h"
#include "render/renderer.h"
#include "ui/ui.h"
#include <imgui_internal.h>  // FindWindowByName

static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static constexpr double kJobSeconds = 120;
static const char* const kFreePorts = " --login-port 0 --lobby-port 0 --match-port 0";
static const char* const kMap = "test/map";

struct BakeTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
    fs::path data;
    bool drawing = false;
    double firstBarMs = -1, firstStageMs = -1, worstFrameMs = 0;
};

static void check(BakeTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "ok    " : "FAIL  ") + what + "\n";
    test.ok &= passed;
}
static int run_and_wait(const std::string& commandLine, const fs::path& folder) {
    std::wstring command = fs::u8path(commandLine).wstring();
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(),
                        &startup, &process))
        return -1;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
    return (int)code;
}
static std::map<std::string, std::vector<uint8_t>> folder_bytes(const fs::path& folder) {
    std::map<std::string, std::vector<uint8_t>> files;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::recursive_directory_iterator();
         it.increment(error))
        if (it->is_regular_file()) {
            std::ifstream in(it->path(), std::ios::binary);
            files[fs::relative(it->path(), folder).u8string()] = {std::istreambuf_iterator<char>(in), {}};
        }
    return files;
}
static void write_bytes(const fs::path& path, const std::string& bytes) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream(path, std::ios::binary) << bytes;
}

static bool make_fake_game(BakeTest& test) {
    std::error_code error;
    fs::remove_all(test.data, error);
    fs::create_directories(test.data, error);
    Settings& settings = test.editor.settings;
    std::string script = (settings.root / "tests" / "fixtures" / "make_fixtures.py").u8string();
    std::string command =
        python_command(settings) + " -I -B \"" + script + "\" --fake-game \"" + test.data.u8string() + "\"";
    if (run_and_wait(command, settings.root) != 0)
        return false;
    Workspace workspace{"bake test", (test.data / "Survarium" / "game").u8string()};
    workspace.install = (test.data / "test_copy").u8string();
    workspace.data = test.data.u8string();
    settings.workspaces = {workspace};
    settings.wsOpen = 0;
    return true;
}

// Mirrors the frame loop's job handling.
static void frame_jobs(Editor& editor) {
    job_watchdog(editor.jobs);
    if (editor.jobs.done.exchange(false) && editor.jobs.then) {
        auto callback = editor.jobs.then;
        editor.jobs.then = nullptr;
        callback(editor.jobs.code);
    }
}
static void wait_frame(BakeTest& test) {
    frame_jobs(test.editor);
    if (!test.drawing) {
        Sleep(2);
        return;
    }
    auto started = std::chrono::steady_clock::now();
    draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    test.worstFrameMs = std::max(test.worstFrameMs, milliseconds);
}

struct JobRun {
    bool forward = true;
    Task last;
};
// Until the task ends (or kJobSeconds); `during` sees every snapshot.
static JobRun follow_job(BakeTest& test, const std::function<void(const Task&)>& during) {
    JobRun run;
    int id = test.editor.jobs.task;
    float fraction = 0;
    auto started = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < kJobSeconds) {
        std::optional<Task> task = task_find(test.editor.tasks, id);
        if (!task)
            break;
        double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        if (test.firstBarMs < 0 && !task->stage.empty())
            test.firstBarMs = milliseconds;
        if (test.firstStageMs < 0 && task->stageIndex > 0)
            test.firstStageMs = milliseconds;
        float now = task_fraction(*task);
        run.forward &= now < 0 || now >= fraction;
        fraction = std::max(fraction, now);
        run.last = *task;
        if (task->state != TaskState::Running && !test.editor.jobs.running)
            break;
        if (during)
            during(*task);
        wait_frame(test);
    }
    frame_jobs(test.editor);
    return run;
}
static std::string joined_stages(const Task& task) {
    std::vector<std::string> stages = task.stagesDone;
    if (task.state != TaskState::Done && task.stageIndex > 0)
        stages.push_back(task.stage);
    std::string text;
    for (const std::string& stage : stages)
        text += (text.empty() ? "" : " > ") + stage;
    return text;
}

// Which Python runs the tools: the setting alone when set, else the package's own, py -3, python; never WindowsApps.
static void test_python_order(BakeTest& test) {
    fs::path bundled = "editor/python/python.exe";
    auto finds = [](std::set<std::string> programs) {
        return [programs](const std::string& command) { return programs.count(command) > 0; };
    };
    std::set<std::string> everything{bundled.u8string(), "py -3", "python", "mine/python.exe"};
    check(test, pick_python("", bundled, finds(everything)) == "\"" + bundled.u8string() + "\"",
          "Python: the package's own python.exe comes first");
    check(test, pick_python("", bundled, finds({"py -3", "python"})) == "py -3",
          "Python: without it the py launcher (py -3)");
    check(test, pick_python("", bundled, finds({"python"})) == "python", "Python: then python on PATH");
    check(test, pick_python("", bundled, finds({})).empty(), "Python: none found gives none");
    check(test, pick_python("py -3", bundled, finds(everything)) == "py -3", "Python: a set command wins");
    check(test, pick_python("other/python.exe", bundled, finds(everything)).empty(),
          "Python: a set command that is not found gives none (no silent fallback)");
    check(test,
          windows_apps_path("X:\\a\\Microsoft\\WindowsApps\\python.exe") &&
              windows_apps_path("a/Microsoft/WindowsApps/py.exe") && !windows_apps_path("X:\\b\\python.exe"),
          "Python: programs under WindowsApps are recognised");
    wchar_t* localAppData = nullptr;
    size_t length = 0;
    _wdupenv_s(&localAppData, &length, L"LOCALAPPDATA");
    fs::path stub = localAppData ? fs::path(localAppData) / "Microsoft" / "WindowsApps" / "python.exe" : fs::path();
    free(localAppData);
    check(test, !python_found(stub.u8string()), "Python: the Microsoft Store's python.exe never counts");
}

// A bake that cannot start opens the Bake window with the reason and the fix; nothing starts.
static void test_refusal(BakeTest& test) {
    Editor& editor = test.editor;
    UiState& ui = test.ui;
    std::string python = editor.settings.python;
    editor.settings.python = "no-such-python-vostok -3";
    ui.showBake = false;
    int lastTask = editor.jobs.task;
    request_bake(editor, ui, true);
    editor.settings.python = python;
    // Without a map open the first reason is the missing map.
    const char* expected = test.drawing ? "Python was not found" : "No map is open";
    BakeFix fix = test.drawing ? BakeFix::Preferences : BakeFix::OpenProject;
    check(test, ui.showBake && ui.bakeRefusal.reason.find(expected) != std::string::npos && ui.bakeRefusal.fix == fix,
          "a refused bake opens the Bake window with its reason: " + ui.bakeRefusal.reason);
    check(test, !editor.jobs.running && editor.jobs.task == lastTask && !editor.playAfterBake,
          "a refused bake starts nothing");
    ui.bakeRefusal = {};
    ui.showBake = false;
}
static void test_bake(BakeTest& test) {
    run_bake(test.editor, kMap);
    JobRun run = follow_job(test, nullptr);
    check(test, run.last.state == TaskState::Done, "bake done");
    std::string stages = joined_stages(run.last);
    check(test, stages == "check > collect > normalize > validate > prepare > checksums > write > deliver",
          "bake stages in order: " + stages);
    check(test, run.forward, "bake progress only moved forward");
    check(test, fs::exists(test.data / "test_copy" / "game" / "resources.01.db"), "test copy holds the baked archive");
}
// The bake's test hook holds it at the write stage, so the cancel lands there.
static void test_cancel(BakeTest& test) {
    auto before = folder_bytes(test.data / "test_copy");
    write_bytes(test.data / "overlay" / "textures" / "test" / "second.txt", "a second file to bake");
    SetEnvironmentVariableW(L"VOSTOK_BAKE_TEST_PAUSE", L"write");  // the bake's child inherits it
    run_bake(test.editor, kMap);
    SetEnvironmentVariableW(L"VOSTOK_BAKE_TEST_PAUSE", nullptr);
    JobRun run = follow_job(test, [&test](const Task& task) {
        if (task.stage == "write" && !task.cancelRequested)
            cancel_bake(test.editor);
    });
    check(test, run.last.state == TaskState::Cancelled, "cancel in the write stage: cancelled");
    check(test, folder_bytes(test.data / "test_copy") == before, "cancelled bake: test copy byte for byte as before");
}
static void test_failure(BakeTest& test) {
    auto before = folder_bytes(test.data / "test_copy");
    fs::path broken = test.data / "overlay" / "projects" / "test" / "broken" / "client_project";
    write_bytes(broken, "damaged");
    run_bake(test.editor, kMap);
    JobRun run = follow_job(test, nullptr);
    std::error_code error;
    fs::remove_all(broken.parent_path(), error);
    check(test, run.last.state == TaskState::Failed, "damaged project: failed");
    check(test, run.last.stage == "validate" && run.last.file == "projects/test/broken/client_project",
          "failure names the stage and the file: " + run.last.stage + ", " + run.last.file);
    check(test, !run.last.fix.empty() && !run.last.reason.empty(), "failure says what went wrong and what to do");
    check(test, folder_bytes(test.data / "test_copy") == before, "failed bake: test copy byte for byte as before");
}
static void test_play(BakeTest& test) {
    run_play_test(test.editor, kMap, std::string(" --fake-game 0.5") + kFreePorts);
    JobRun run = follow_job(test, nullptr);
    check(test, run.last.state == TaskState::Done, "play test with the fake game: done");
    std::string stages = joined_stages(run.last);
    check(
        test,
        stages ==
            "server listening > game started > logged in > in the lobby > loading the map > in the match > game closed",
        "play test stages: " + stages);
    run_play_test(test.editor, kMap, std::string(" --fake-game 120") + kFreePorts);
    auto started = std::chrono::steady_clock::now();
    run = follow_job(test, [&test](const Task& task) {
        if (task.stage == "in the match" && !task.cancelRequested)
            stop_play_test(test.editor);
    });
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    check(test, run.last.state == TaskState::Cancelled && run.last.stage == "game closed",
          "Stop in the match: the fake game ended, the play test stopped");
    check(test, seconds < kStopGraceSeconds, "Stop took less than the grace time (no forced end)");
}

static void clear_tasks(Tasks& tasks) {
    std::lock_guard<std::mutex> lock(tasks.mutex);
    tasks.list.clear();
}
static int picture_task(Editor& editor, const char* kind, const char* name, std::initializer_list<const char*> lines) {
    bool cancellable = strcmp(kind, "bake") == 0 || strcmp(kind, "play") == 0;
    int id = task_begin(editor.tasks, kind, name, "starting Python", cancellable);
    for (const char* line : lines)
        apply_progress_line(editor.tasks, id, parse_progress_line(line));
    return id;
}
enum ButtonPicture {
    SHOW_READY,
    SHOW_BAKING,
    SHOW_STARTING,
    SHOW_IN_GAME,
    SHOW_FAILED,
    SHOW_COUNT
};
static void show_button_state(Editor& editor, ButtonPicture state) {
    clear_tasks(editor.tasks);
    if (state == SHOW_BAKING)
        picture_task(
            editor, "bake", "Bake test/map",
            {"[stage 7/8] write", "[5/6] generating resources.01.db", "[bytes 25165824/41943040] resources.01.db"});
    if (state == SHOW_STARTING)
        picture_task(editor, "play", "Play test/map", {"[stage 5/7] loading the map"});
    if (state == SHOW_IN_GAME)
        picture_task(editor, "play", "Play test/map", {"[stage 6/7] in the match"});
    if (state == SHOW_FAILED)
        task_end(editor.tasks, picture_task(editor, "bake", "Bake test/map", {"[stage 4/8] validate"}),
                 TaskState::Failed, "the map project is not a binary config file", "projects/test/map/client_project",
                 "Open the map in the editor and save it again");
}
static void picture_buttons(BakeTest& test, const fs::path& out) {
    const UINT cropWidth = 560, cropTop = 22, cropHeight = 34;  // the toolbar's right part, under the menu bar
    std::vector<uint8_t> sheet;
    Editor& editor = test.editor;
    for (int state = 0; state < SHOW_COUNT; state++) {
        show_button_state(editor, (ButtonPicture)state);
        draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
        std::vector<uint8_t> frame = read_ui_picture(test.renderer, kTestWidth, kTestHeight);
        for (UINT row = 0; row < cropHeight; row++) {
            const uint8_t* start = frame.data() + ((size_t)(cropTop + row) * kTestWidth + kTestWidth - cropWidth) * 4;
            sheet.insert(sheet.end(), start, start + cropWidth * 4);
        }
    }
    write_bmp_pixels(out.wstring() + L".buttons.bmp", sheet, cropWidth, cropHeight * SHOW_COUNT);
}
struct ToolbarPicture {
    UINT width, height;
    float scale;
    const wchar_t* name;
};
static const ToolbarPicture kToolbarPictures[] = {{1280, 720, 1, L"1280x720_100"},
                                                  {1280, 720, 1.5f, L"1280x720_150"},
                                                  {1280, 720, 2, L"1280x720_200"},
                                                  {1024, 768, 1.5f, L"1024x768_150"}};
// As the editor does after a change in Preferences.
static void set_picture_scale(BakeTest& test, float scale) {
    const Settings& settings = test.editor.settings;
    theme::setup(test.ui.theme, settings.exeDir, settings.settingsDir, scale, test.editor.log, test.renderer.dev);
    test.ui.theme.still = true;                // as start_offscreen_ui: pictures repeat
    ImGui_ImplDX11_InvalidateDeviceObjects();  // the next frame uploads the new font atlas
}
static UINT add_toolbar_rows(BakeTest& test, UINT width, UINT height, std::vector<uint8_t>& sheet) {
    const ImGuiWindow* toolbar = ImGui::FindWindowByName("##toolbar");
    UINT top = (UINT)toolbar->Pos.y;
    UINT rows = (UINT)toolbar->Size.y;
    std::vector<uint8_t> frame = read_ui_picture(test.renderer, width, height);
    sheet.insert(sheet.end(), frame.begin() + (size_t)top * width * 4,
                 frame.begin() + (size_t)(top + rows) * width * 4);
    return rows;
}
// Several sizes and scales: the room decides which toolbar groups stay and the button's form.
static void picture_toolbars(BakeTest& test, const fs::path& out) {
    for (const ToolbarPicture& picture : kToolbarPictures) {
        set_picture_scale(test, picture.scale);
        std::vector<uint8_t> sheet;
        UINT rows = 0;
        for (ButtonPicture state : {SHOW_READY, SHOW_BAKING, SHOW_FAILED}) {
            show_button_state(test.editor, state);
            draw_ui_frames(test.editor, test.renderer, test.ui, picture.width, picture.height);
            rows += add_toolbar_rows(test, picture.width, picture.height, sheet);
        }
        write_bmp_pixels(out.wstring() + L".toolbar_" + picture.name + L".bmp", sheet, picture.width, rows);
    }
    set_picture_scale(test, 1);
    clear_tasks(test.editor.tasks);
}
static void picture_task_list(BakeTest& test, const fs::path& out) {
    Editor& editor = test.editor;
    clear_tasks(editor.tasks);
    task_end(editor.tasks, picture_task(editor, "bake", "Bake test/map", {"[stage 8/8] deliver"}), TaskState::Done);
    task_end(editor.tasks, picture_task(editor, "bake", "Bake test/map", {"[stage 7/8] write"}), TaskState::Cancelled);
    task_end(editor.tasks, picture_task(editor, "bake", "Bake test/map", {"[stage 4/8] validate"}), TaskState::Failed,
             "the map project is not a binary config file (damaged?)", "projects/test/broken/client_project",
             "Open the map in the editor and save it again, or delete this file from the overlay folder");
    picture_task(editor, "index", "Asset index", {"[stage 2/3] reading sizes", "[1200/3400] models"});
    picture_task(
        editor, "bake", "Bake test/map",
        {"[stage 7/8] write", "[5/6] generating resources.01.db", "[bytes 25165824/41943040] resources.01.db"});
    test.ui.openTaskList = true;
    draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".tasks.bmp", kTestWidth, kTestHeight);
    ImGui::ClosePopupsOverWindow(nullptr, false);  // as a click outside the list
}
static void picture_bake_window(BakeTest& test, const fs::path& out) {
    Editor& editor = test.editor;
    clear_tasks(editor.tasks);
    picture_task(editor, "bake", "Bake test/map",
                 {"[stage 1/8] check", "[stage 2/8] collect", "[1/9] packing projects/test/map/client_project",
                  "[stage 3/8] normalize", "[stage 4/8] validate", "[stage 5/8] prepare", "[stage 6/8] checksums",
                  "[stage 7/8] write", "[7/9] generating resources.01.db",
                  "[bytes 25165824/41943040] resources.01.db"});
    test.ui.showBake = true;
    test.ui.bakeSetup = false;
    draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".window.bmp", kTestWidth, kTestHeight);
    clear_tasks(editor.tasks);
    task_end(
        editor.tasks,
        picture_task(editor, "bake", "Bake test/map",
                     {"[stage 1/8] check", "[stage 2/8] collect", "[stage 3/8] normalize", "[stage 4/8] validate"}),
        TaskState::Failed, "the map project is not a binary config file (damaged?)",
        "projects/test/broken/client_project",
        "Open the map in the editor and save it again, or delete this file from the overlay folder");
    draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".failure.bmp", kTestWidth, kTestHeight);
    clear_tasks(editor.tasks);
    test.ui.bakeRefusal = bake_refusal(BakeFacts{true, true, true, true, false, "", ""}, true);
    draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight);
    write_ui_picture(test.renderer, out.wstring() + L".refusal.bmp", kTestWidth, kTestHeight);
    test.ui.bakeRefusal = {};
    test.ui.showBake = false;
}

// The times vary from run to run, so they stay out of the report.
static void write_times(const BakeTest& test) {
    char text[300];
    snprintf(text, sizeof text,
             "first bar with a stage label: %.1f ms after the bake started\nfirst stage from the tool: %.1f ms\n"
             "worst UI frame while jobs ran: %.1f ms (%s)\n",
             test.firstBarMs, test.firstStageMs, test.worstFrameMs, test.drawing ? "map open, UI drawn" : "no UI");
    write_bytes(test.data / "times.txt", text);
}

int cli_bake_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    BakeTest test{editor, renderer, ui};
    test.data = args.out.parent_path() / "bake_test_data";
    test.drawing = args.vfsOk && open_project(editor, renderer, args.project);
    if (test.drawing) {
        start_offscreen_ui(editor, renderer, ui);
        ensure_commands(editor, ui);
    }
    bool made = make_fake_game(test);
    check(test, made, "fake game and overlay made (tests/fixtures/make_fixtures.py --fake-game)");
    test_python_order(test);
    if (made) {
        test_refusal(test);
        test_bake(test);
        test_cancel(test);
        test_failure(test);
        test_play(test);
        check(test, test.firstBarMs >= 0 && test.firstBarMs < 100, "the bar showed a stage label within 100 ms");
        write_times(test);
    }
    if (test.drawing) {
        picture_buttons(test, args.out);
        picture_task_list(test, args.out);
        picture_bake_window(test, args.out);
        picture_toolbars(test, args.out);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    write_bytes(args.out, test.report);
    return test.ok ? 0 : 1;
}
