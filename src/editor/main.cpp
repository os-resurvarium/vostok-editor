// Vostok Editor: a 3D map editor for Survarium 0.69 map projects; main.cpp holds only wWinMain.
#include "app/app.h"
#include "app/editor.h"
#include "cli/cli.h"
#include "core/settings.h"
#include "render/device.h"
#include "render/renderer.h"
#include "ui/ui.h"

static int run_offscreen_mode(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (args.mode == "--contact")
        return cli_contact(editor.vfs, renderer, args);
    if (args.mode == "--particle-shots")
        return cli_particle_shots(editor, renderer, args);
    if (args.mode == "--decal-shots")
        return cli_decal_shots(editor, renderer, ui, args);
    if (args.mode == "--decal-test")
        return cli_decal_test(editor, renderer, ui, args);
    if (args.mode == "--decal-bench")
        return cli_decal_bench(editor, renderer, ui, args);
    if (args.mode == "--view-bench")
        return cli_view_bench(editor, renderer, ui, args);
    if (args.mode == "--particle-test")
        return cli_particle_test(editor, renderer, ui, args);
    if (args.mode == "--particle-bench")
        return cli_particle_bench(editor, renderer, ui, args);
    if (args.mode == "--media-test")
        return cli_media_test(editor, renderer, ui, args);
    if (args.mode == "--media-bench")
        return cli_media_bench(editor, renderer, ui, args);
    if (args.mode == "--browser-bench")
        return cli_browser_bench(editor, renderer, ui, args);
    if (args.mode == "--browser-test")
        return cli_browser_test(editor, renderer, ui, args);
    if (args.mode == "--outliner-test")
        return cli_outliner_test(editor, renderer, ui, args);
    if (args.mode == "--outliner-bench")
        return cli_outliner_bench(editor, renderer, ui, args);
    if (args.mode == "--prefab-test")
        return cli_prefab_test(editor, renderer, ui, args);
    if (args.mode == "--prefab-bench")
        return cli_prefab_bench(editor, renderer, ui, args);
    if (args.mode == "--workflow-test")
        return cli_workflow_test(editor, renderer, ui, args);
    if (args.mode == "--bake-test")
        return cli_bake_test(editor, renderer, ui, args);
    if (args.mode == "--window-test")
        return cli_window_test(editor, renderer, ui, args);
    if (args.mode == "--workflow-bench")
        return cli_workflow_bench(editor, renderer, ui, args);
    if (args.mode == "--autosave-crash")
        return cli_autosave_crash(editor, renderer, args);
    if (args.mode == "--autosave-recover")
        return cli_autosave_recover(editor, renderer, ui, args);
    if (args.project == "-")
        return cli_shot_prompt(editor, renderer, ui, args);
    return cli_shot(editor, renderer, ui, args);
}

// Without a mode flag it opens the editor window; a mode flag (cli/args.cpp) runs a headless check or tool.
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // Static: they live until the process exits, as a job thread may still be writing to the log.
    static Editor editor;
    static Renderer renderer;
    static UiState ui;
    static WindowContext windowContext{&editor, &renderer, &ui};
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    fs::path exeDir = fs::path(exe).parent_path();
    editor.settings.exeDir = exeDir;
    apply_tools_dir(editor.settings);
    _wputenv_s(L"VOSTOK_EXE", exe);  // helpers that call the editor back (mapkit.py) find it here
    find_settings_file(editor.settings, exeDir);
    watch_crashes(editor.settings);
    editor.settings.overlay = editor.settings.root / "work" / "overlay";
    CliArgs args;
    parse_command_line(editor, renderer, ui, argc, argv, args);
    // Headless default: the first Steam Survarium and the repository's 0.47 copy (none: the 0.47 checks are skipped).
    if (!args.mode.empty() && editor.settings.game069.empty()) {
        std::vector<std::string> steamGames = find_steam_games();
        if (!steamGames.empty())
            editor.settings.game069 = fs::u8path(steamGames[0]);
        if (args.mode == "--live-test")
            editor.settings.workspaces[0].game = editor.settings.game069.u8string();
    }
    if (!args.mode.empty() && editor.settings.game047.empty() &&
        has_archives(editor.settings.root / "game047" / "game"))
        editor.settings.game047 = editor.settings.root / "game047" / "game";
    editor.settings.headless = !args.mode.empty();
    editor.sounds.player.muted = editor.settings.headless;  // checks never make a sound
    renderer.clockStart = GetTickCount64();
    renderer.clockStopped = editor.settings.headless;
    editor.vfs.overlay = editor.settings.overlay;
    args.vfsOk = !args.mode.empty() && (args.project != "-" || args.mode == "--contact") &&
                 editor.vfs.open(editor.settings.game069, args.err);
    if (args.mode == "--import")
        return cli_import(editor, renderer, ui, args);
    if (args.mode == "--live-test" || args.mode == "--inject")
        editor.settings.headless = true;  // checks only; the editor opens game folders

#ifdef VOSTOK_RELEASE
    if (args.mode == "--inject" || args.mode == "--live-test")
        return 2;  // not part of a release
#else
    if (args.mode == "--inject")
        return cli_inject(editor.settings, args);
    if (args.mode == "--live-test")
        return cli_live_test(editor, renderer, args);
#endif
    if (args.mode == "--selftest")
        return cli_selftest(editor, renderer, ui, args);
    if (args.mode == "--command-test")
        return cli_command_test(editor, renderer, ui, args);
    if (args.mode == "--autosave-test")
        return cli_autosave_test(editor, args);  // its children draw; it only starts and compares them

    WNDCLASSEXW wc{sizeof(wc),
                   CS_CLASSDC,
                   WndProc,
                   0,
                   0,
                   inst,
                   LoadIconW(inst, MAKEINTRESOURCEW(1)),  // resources/vostok.rc
                   LoadCursor(nullptr, IDC_ARROW),
                   nullptr,
                   nullptr,
                   L"VostokEditor",
                   (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR)};
    RegisterClassExW(&wc);
    // The modes left draw offscreen into a hidden window (the editor shows its window itself).
    bool offscreen = !args.mode.empty();
    if (offscreen && !args.shotAnom)
        renderer.fxOff = true;  // headless runs draw anomaly effects only on request
    renderer.window =
        CreateWindowW(wc.lpszClassName, L"Vostok Editor " VOSTOK_VERSION_W, WS_OVERLAPPEDWINDOW, 60, 40,
                      offscreen ? 1280 : 1700, offscreen ? 720 : 960, nullptr, nullptr, inst, &windowContext);
    // The debug layer is a developer tool: a release build ignores the switch.
#ifdef VOSTOK_RELEASE
    fs::path debugLog;
#else
    fs::path debugLog = editor.settings.d3dDebug ? exeDir / "d3d_debug.log" : fs::path();
#endif
    if (!init_d3d(renderer, renderer.window, debugLog)) {
        MessageBoxW(nullptr,
                    L"Direct3D 11 could not be started. Update your graphics driver (from the maker of your graphics "
                    L"card) and start Vostok Editor again.",
                    L"Vostok Editor", MB_OK | MB_ICONERROR);
        return 1;
    }
    return offscreen ? run_offscreen_mode(editor, renderer, ui, args) : run_editor(editor, renderer, ui);
}
