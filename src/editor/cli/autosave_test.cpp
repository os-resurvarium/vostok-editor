// Headless --autosave-test: crash and recovery end to end, through two child editor processes.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/autosave.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/terrain_sculpt.h"
#include "ui/ui.h"

// kPictureTime is fixed so the recovery picture is the same in every run.
static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static constexpr int64_t kPictureTime = 1795000000;
static constexpr DWORD kChildTimeoutMs = 300000;

static void write_file(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream(path, std::ios::binary).write((const char*)bytes.data(), (std::streamsize)bytes.size());
}
static std::vector<uint8_t> read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
static void use_test_folder(Editor& editor, const fs::path& folder) {
    editor.settings.workspaces = {
        Workspace{"autosave test", editor.settings.game069.u8string(), "", "", folder.u8string()}};
    editor.settings.wsOpen = 0;
}

// Waits to be ended by the test (ten minutes at most, should the test be gone).
int cli_autosave_crash(Editor& editor, Renderer& renderer, const CliArgs& args) {
    fs::path folder = args.out;
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    use_test_folder(editor, folder);
    session_begin(editor.settings);
    session_note_data(editor.settings, folder);
    set_property(editor, renderer, L_VISUAL, 0, "position", "10,20,30");
    set_property(editor, renderer, L_CLIENT, 0, "position", "-5,6,7");
    select_only(editor, {L_VISUAL, 1});
    delete_sel(editor, renderer);
    XMFLOAT3 ground;
    if (ground_point(editor, ground))
        ground_stroke(editor, renderer, ground, G_RAISE);
    if (!autosave_now(editor))
        return 3;
    autosave_wait(editor.autosaver);
    write_file(folder / "expected.bin", project_bytes(editor));
    write_file(folder / "autosave_report.txt",
               std::vector<uint8_t>(editor.autosaver.report.begin(), editor.autosaver.report.end()));
    set_property(editor, renderer, L_VISUAL, 2, "position", "1,1,1");  // after the autosave: lost by the crash
    write_file(folder / "ready", {});
    for (int second = 0; second < 600; second++)
        Sleep(1000);
    return 4;
}

static void draw_recovery(Editor& editor, Renderer& renderer, UiState& ui, const fs::path& folder) {
    std::vector<int64_t> times;
    for (AutosaveEntry& entry : ui.recovery.entries) {
        times.push_back(entry.time);
        entry.time = kPictureTime;
    }
    start_offscreen_ui(editor, renderer, ui);
    draw_ui_frames(editor, renderer, ui, kTestWidth, kTestHeight);
    write_ui_picture(renderer, folder / "recovery.bmp", kTestWidth, kTestHeight);
    for (size_t index = 0; index < times.size(); index++)
        ui.recovery.entries[index].time = times[index];
}
// Makes `count` more autosaves; returns how many files the map's folder keeps.
static size_t rotate_autosaves(Editor& editor, Renderer& renderer, int count) {
    for (int save = 0; save < count; save++) {
        set_property(editor, renderer, L_VISUAL, 3, "position", std::to_string(save) + ",2,3");
        Sleep(5);  // a millisecond of its own in the file name
        autosave_now(editor);
        autosave_wait(editor.autosaver);
    }
    size_t files = 0;
    std::error_code error;
    fs::path mapFolder = autosave_root(editor.settings.overlay) / fs::u8path(autosave_folder_name(editor.project.name));
    for (const auto& entry : fs::directory_iterator(mapFolder, error))
        files += entry.path().extension() == ".vautosave";
    return files;
}
int cli_autosave_recover(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    fs::path folder = args.out;
    std::string report;
    auto check = [&](bool passed, const std::string& what) {
        report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    };
    use_test_folder(editor, folder);
    std::vector<fs::path> crashed = session_begin(editor.settings);
    std::error_code error;
    check(crashed.size() == 1 && fs::equivalent(crashed[0], folder, error),
          "the crashed run's session file found, naming its data folder");
    offer_recovery(editor, ui, crashed);
    bool offered = ui.recovery.shown && ui.recovery.entries.size() == 1 && ui.recovery.entries[0].map == args.project;
    check(offered, "its autosave of " + args.project + " offered (newer than any saved copy)");
    if (!args.vfsOk || !offered)
        return 2;
    draw_recovery(editor, renderer, ui, folder);
    std::vector<uint8_t> opened;
    if (open_project(editor, renderer, args.project)) {
        terr_collect(editor, true);  // the ground files in memory, as a stroke (and the recovery's undo) leaves them
        opened = project_bytes(editor);
    }
    bool recovered = recover_entry(editor, renderer, ui, ui.recovery.entries[0]);
    write_file(folder / "recovered.bin", project_bytes(editor));
    fs::path userProject = editor.settings.overlay / "projects" / fs::u8path(args.project) / "client_project";
    check(recovered && editor.project.dirty && !fs::exists(userProject),
          "recovered into the map, unsaved; the user's project file never written");
    undo(editor, renderer);
    check(project_bytes(editor) == opened, "undo of \"Recover autosave\" gives the map as opened, byte for byte");
    redo(editor, renderer);
    editor.settings.autosaveKeep = 3;
    size_t kept = rotate_autosaves(editor, renderer, 4);
    check(kept == 3, "5 autosaves made with 3 kept per map: " + std::to_string(kept) + " files left");
    session_end(editor.settings);
    check(fs::is_empty(folder / "sessions", error), "a clean exit removes the session file");
    write_file(folder / "recover.txt", std::vector<uint8_t>(report.begin(), report.end()));
    return 0;
}

static HANDLE start_child(const std::string& mode, const std::string& map, const fs::path& folder,
                          const fs::path& game) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --settings \"" + (folder / "settings.ini").wstring() +
                           L"\" --overlay \"" + (folder / "overlay").wstring() + L"\" --game \"" + game.wstring() +
                           L"\" " + fs::u8path(mode).wstring() + L" " + fs::u8path(map).wstring() + L" \"" +
                           folder.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}
static bool wait_for_file(const fs::path& file, HANDLE process) {
    for (DWORD waited = 0; waited < kChildTimeoutMs; waited += 100) {
        if (fs::exists(file))
            return true;
        if (WaitForSingleObject(process, 100) == WAIT_OBJECT_0)
            return fs::exists(file);
    }
    return false;
}
static bool crash_child(const std::string& map, const fs::path& folder, const fs::path& game, std::string& report) {
    HANDLE child = start_child("--autosave-crash", map, folder, game);
    bool ready = child && wait_for_file(folder / "ready", child);
    if (child) {
        TerminateProcess(child, 99);
        WaitForSingleObject(child, kChildTimeoutMs);
        CloseHandle(child);
    }
    std::vector<uint8_t> autosaved = read_file(folder / "autosave_report.txt");
    report += std::string(ready ? "  ok   " : "  FAIL ") + "the editor edited " + map + ", autosaved (\"" +
              std::string(autosaved.begin(), autosaved.end()) + "\"), edited on and was ended\n";
    return ready;
}

int cli_autosave_test(Editor& editor, const CliArgs& args) {
    fs::path folder = args.out.parent_path() / "autosave_test_data";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder, error);
    std::string report;
    bool ok = crash_child(args.project, folder, editor.settings.game069, report);
    HANDLE child = ok ? start_child("--autosave-recover", args.project, folder, editor.settings.game069) : nullptr;
    DWORD exitCode = 1;
    if (child) {
        WaitForSingleObject(child, kChildTimeoutMs);
        GetExitCodeProcess(child, &exitCode);
        CloseHandle(child);
    }
    std::vector<uint8_t> lines = read_file(folder / "recover.txt");
    report += std::string(lines.begin(), lines.end());
    std::vector<uint8_t> expected = read_file(folder / "expected.bin");
    bool equal = !expected.empty() && expected == read_file(folder / "recovered.bin");
    report += std::string(equal ? "  ok   " : "  FAIL ") +
              "the recovered project equals the autosaved state byte for byte (" + std::to_string(expected.size()) +
              " bytes)\n";
    ok &= exitCode == 0 && equal && report.find("FAIL") == std::string::npos;
    fs::copy_file(folder / "recovery.bmp", args.out.wstring() + L".bmp", fs::copy_options::overwrite_existing, error);
    report += ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return ok ? 0 : 1;
}
