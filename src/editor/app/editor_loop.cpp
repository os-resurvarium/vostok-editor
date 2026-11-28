#include "app/app.h"
#include "app/background_tasks.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/autosave.h"
#include "project/project.h"
#include "project/workspace.h"
#include "render/d3d_debug.h"
#include "render/device.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/viewport.h"
#include "ui/ui.h"

static float window_ui_scale(const Settings& settings, HWND window) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
    int screenHeight = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
    return theme::ui_scale(settings.uiScale, ImGui_ImplWin32_GetDpiScaleForHwnd(window), screenHeight);
}

// The window as created (main.cpp), centred on its screen's work area; maximised when that is smaller (a laptop, a
// high Windows scaling). Returns how to show it.
static int place_window(HWND window) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT& work = monitor.rcWork;
    RECT frame{};
    GetWindowRect(window, &frame);
    int width = frame.right - frame.left, height = frame.bottom - frame.top;
    bool tooBig = width > work.right - work.left || height > work.bottom - work.top;
    width = std::min(width, (int)(work.right - work.left));  // restored from maximised, it still fits
    height = std::min(height, (int)(work.bottom - work.top));
    SetWindowPos(window, nullptr, (work.left + work.right - width) / 2, (work.top + work.bottom - height) / 2, width,
                 height, SWP_NOZORDER | SWP_NOACTIVATE);
    return tooBig ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT;
}

static void start_editor(Editor& editor, Renderer& renderer, UiState& ui) {
    ShowWindow(renderer.window, place_window(renderer.window));
    UpdateWindow(renderer.window);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    ui.layoutIni = (editor.settings.settingsDir / "VostokEditor_layout.ini").u8string();
    io.IniFilename = ui.layoutIni.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    if (!load_settings(editor.settings)) {
        first_run_defaults(editor.settings);
        save_settings(editor.settings);
    }
    theme::setup(ui.theme, editor.settings.exeDir, editor.settings.settingsDir,
                 window_ui_scale(editor.settings, renderer.window), editor.log, renderer.dev);
    ImGui_ImplWin32_Init(renderer.window);
    ImGui_ImplDX11_Init(renderer.dev, renderer.ctx);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // folder pickers
    // A session file left by a run that did not close cleanly: offer its autosaves.
    offer_recovery(editor, ui, session_begin(editor.settings));
    // A single game folder (the usual Steam install) opens by itself, as does the last one when asked to; else, or when
    // that fails, the Game folders window asks.
    const std::vector<Workspace>& folders = editor.settings.workspaces;
    for (int index = 0; index < (int)folders.size(); index++) {
        bool last = editor.settings.autoOpenLast && folders[index].name == editor.settings.lastWs;
        bool chosen = folders.size() == 1 || last;
        if (chosen && open_workspace(editor, renderer, ui, index))
            break;
    }
    ui.showWorkspaces = editor.settings.wsOpen < 0;
    editor.log.status = editor.settings.wsOpen >= 0 ? editor.log.status : "choose a game folder";
}

static bool pump_messages() {
    bool quit = false;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT)
            quit = true;
    }
    return !quit;
}

// ResizeBuffers fails while anything holds the back buffer, a view bound since the last frame included.
static void apply_resize(Editor& editor, Renderer& renderer) {
    if (!renderer.resizeW || !renderer.resizeH)
        return;
    renderer.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    release_targets(renderer);
    HRESULT result = renderer.swap->ResizeBuffers(0, renderer.resizeW, renderer.resizeH, DXGI_FORMAT_UNKNOWN, 0);
    if (SUCCEEDED(result)) {
        renderer.width = renderer.resizeW;
        renderer.height = renderer.resizeH;
    } else {
        char line[96];
        snprintf(line, sizeof line, "window resize failed (ResizeBuffers 0x%08lx): the picture keeps its size",
                 (unsigned long)result);
        logln(editor.log, line);
    }
    renderer.resizeW = renderer.resizeH = 0;
    if (!create_targets(renderer))
        logln(editor.log, "no back buffer views after a resize: nothing is drawn until the next one");
}

// Job callbacks run here, on the UI thread.
static void finish_job(Editor& editor) {
    job_watchdog(editor.jobs);
    if (editor.jobs.done.exchange(false) && editor.jobs.then) {
        auto callback = editor.jobs.then;
        editor.jobs.then = nullptr;
        callback(editor.jobs.code);
    }
}

static void draw_frame(Editor& editor, Renderer& renderer, UiState& ui, float dt) {
    if (ui.reloadTheme) {
        ui.reloadTheme = false;  // between frames: ImGui's style must not change inside one (also a new scale)
        theme::setup(ui.theme, editor.settings.exeDir, editor.settings.settingsDir,
                     window_ui_scale(editor.settings, renderer.window), editor.log, renderer.dev);
        ImGui_ImplDX11_InvalidateDeviceObjects();  // the next frame uploads the new font atlas
    }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    viewport_input(editor, renderer, dt);
    draw_ui(editor, renderer, ui);
    ImGui::Render();
    if (editor.project.loaded)
        render_scene(editor, renderer, ui, renderer.width, renderer.height, renderer.rtvSrgb, renderer.depth);
    else {
        ImVec4 empty = theme::vec(theme::BG_BASE);
        float clearColor[4] = {empty.x, empty.y, empty.z, 1};
        renderer.ctx->ClearRenderTargetView(renderer.rtv, clearColor);
    }
    d3d_debug_drain();
    if (editor.project.loaded && renderer.gameView.shown) {
        XMFLOAT4X4 viewProjection = renderer.viewProj;
        gv_render(editor, renderer, ui, dt);
        renderer.viewProj = viewProjection;
        d3d_debug_drain();  // the messages of the game view's frame reach the log before the next step
    }  // picking keeps the main view
    renderer.ctx->OMSetRenderTargets(1, &renderer.rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    renderer.swap->Present(1, 0);
    d3d_debug_drain();
    std::string title = "Vostok Editor - " +
                        (editor.settings.wsOpen >= 0 ? editor.settings.workspaces[editor.settings.wsOpen].name + " - "
                                                     : std::string()) +
                        (editor.project.loaded ? editor.project.name : std::string("no map")) +
                        (editor.project.dirty ? " *" : "");
    SetWindowTextW(renderer.window, fs::u8path(title).wstring().c_str());
}

int run_editor(Editor& editor, Renderer& renderer, UiState& ui) {
    start_editor(editor, renderer, ui);
    LARGE_INTEGER freq, last;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    while (pump_messages()) {
        apply_resize(editor, renderer);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = std::min(0.1f, (float)(now.QuadPart - last.QuadPart) / freq.QuadPart);
        last = now;
        finish_job(editor);
        follow_background_tasks(editor, renderer, ui.browser.shown);
        gv_resize(renderer);
        if (renderer.rtv)
            draw_frame(editor, renderer, ui, dt);
        autosave_tick(editor);
    }
    session_end(editor.settings);
    theme::free_grain(ui.theme);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
