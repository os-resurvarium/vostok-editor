// Headless --window-test: windows a user opens come up whole and in front, wherever an old layout left them.
// Mouse and keys are ImGui events.
#include "cli/cli.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/renderer.h"
#include "ui/panel_titles.h"
#include "ui/ui.h"
#include <imgui_internal.h>

static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
// Saved by a run on a 2560 x 1440 screen: the owner's floating windows, and a Bake window folded far off this one.
static const char* const kOldLayout = "[Window][###bake]\nPos=2300,1500\nSize=760,420\nCollapsed=1\n"
                                      "[Window][###Game view]\nPos=742,313\nSize=825,587\nCollapsed=0\n"
                                      "[Window][Game folders]\nPos=219,288\nSize=1246,345\nCollapsed=0\n"
                                      "[Window][Open project]\nPos=60,60\nSize=650,700\nCollapsed=1\n"
                                      "[Window][###playintro]\nPos=442,220\nSize=800,313\nCollapsed=0\n";

struct WindowTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
    ImVec2 rest{kTestWidth / 2.f, kTestHeight / 2.f};  // where the mouse waits: the empty 3D view
};

static void check(WindowTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static void frame(WindowTest& test, ImVec2 mouse, bool buttonDown = false, ImGuiKey key = ImGuiKey_None) {
    draw_ui_input_frame(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, mouse, buttonDown, false, key);
}
static void settle(WindowTest& test) {
    for (int step = 0; step < 3; step++)
        frame(test, test.rest);
}
// A press frame and a release frame, then the frames that let windows and popups settle.
static void click(WindowTest& test, ImVec2 at) {
    frame(test, at, true);
    frame(test, at, false);
    settle(test);
}
static void press(WindowTest& test, ImGuiKey key) {
    frame(test, test.rest, false, key);
    settle(test);
}
// The middle of the span on the row y where the item hovers, found by moving the mouse along the row from the right.
static bool find_item(WindowTest& test, const char* windowName, const char* itemLabel, float y, ImVec2& at,
                      float& right) {
    ImGuiWindow* window = ImGui::FindWindowByName(windowName);
    if (!window)
        return false;
    ImGuiID item = window->GetID(itemLabel);
    float left = -1;
    right = -1;
    for (float x = kTestWidth - 1.f; x >= 0; x -= 2) {
        frame(test, {x, y});
        bool hovered = GImGui->HoveredId == item;
        if (hovered && right < 0)
            right = x;
        if (hovered)
            left = x;
        if (!hovered && right >= 0)
            break;
    }
    at = {(left + right) / 2, y};
    return right >= 0;
}
static float row_middle(const char* windowName) {
    const ImGuiWindow* window = ImGui::FindWindowByName(windowName);
    return window ? window->Pos.y + window->Size.y / 2 : 0;
}

static ImRect work_area() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    return {viewport->WorkPos,
            {viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y}};
}
static bool inside_work_area(const ImGuiWindow* window) {
    ImRect area = work_area();
    area.Expand(0.5f);  // positions are whole pixels
    return area.Contains(window->Rect());
}
// Shown whole: drawn this frame, unfolded, inside the work area and the focused window (so in front).
static bool shown_whole(const ImGuiWindow* window) {
    return window && window->Active && !window->Collapsed && inside_work_area(window) && GImGui->NavWindow == window;
}
static std::string window_id(const char* title) {
    const char* marker = strstr(title, "###");
    return marker ? marker : title;
}
// As a layout file from a bigger screen leaves it: far outside this one, and folded.
static void move_away(const char* title) {
    if (ImGui::FindWindowByName(title)) {
        ImGui::SetWindowPos(title, {kTestWidth + 400.f, kTestHeight + 300.f});
        ImGui::SetWindowCollapsed(title, true);
        return;
    }
    // Loading a layout text here would also drop the dock layout, so the window's saved settings are written directly.
    ImGuiWindowSettings* saved = ImGui::FindWindowSettingsByID(ImHashStr(title));
    if (!saved)
        saved = ImGui::CreateNewWindowSettings(title);
    saved->Pos = ImVec2ih(1700, 1100);
    saved->Size = ImVec2ih(500, 400);
    saved->Collapsed = true;
}

// The toolbar's Bake and play button with the owner's settings (no test copy yet, no 0.47 folder): the Bake window
// comes up whole and in front, from the button, from F8 and when it cannot start.
static void test_bake_window(WindowTest& test) {
    Editor& editor = test.editor;
    UiState& ui = test.ui;
    float toolbarRow = row_middle("##toolbar");
    ImVec2 button;
    float right = 0;
    check(test, find_item(test, "##toolbar", "###play", toolbarRow, button, right),
          "the toolbar's Bake and play button found");
    click(test, button);
    ImGuiWindow* bake = ImGui::FindWindowByName(kBakeTitle);
    check(test, ui.showBake && ui.bakeSetup, "Bake and play without a test copy opens the Bake window's setup");
    check(test, shown_whole(bake), "the Bake window saved folded far off this screen comes up whole and in front");
    show_window(ui.showPreferences, kPreferencesTitle);
    settle(test);
    click(test, button);
    check(test, shown_whole(bake), "pressed again while Preferences covers it: the Bake window is in front again");
    ui.showBake = false;
    ui.showPreferences = false;
    settle(test);
    press(test, ImGuiKey_F8);
    check(test, shown_whole(bake), "F8 opens the Bake window whole and in front");
    ui.showBake = false;
    std::string python = editor.settings.python;
    editor.settings.python = "no-such-python-vostok";
    click(test, button);
    editor.settings.python = python;
    check(test, shown_whole(bake) && ui.bakeRefusal.reason.find("Python was not found") != std::string::npos,
          "a bake that cannot start shows why in the Bake window, whole and in front");
    ui.bakeRefusal = {};
    ui.showBake = false;
    settle(test);
}

struct FloatingWindow {
    const char* title;
    bool* shown;
};
// Every floating window a user opens: saved folded and off the screen, it comes up unfolded, inside and in front.
static void test_floating_windows(WindowTest& test) {
    UiState& ui = test.ui;
    const FloatingWindow windows[] = {
        {kBakeTitle, &ui.showBake},
        {kPlayIntroTitle, &ui.showPlayIntro},
        {kWorkspacesTitle, &ui.showWorkspaces},
        {kOpenProjectTitle, &ui.showOpen},
        {kPortTitle, &ui.showPort},
        {kMeshes047Title, &ui.showImport},
        {kImportTitle, &ui.showImport2},
        {kPreferencesTitle, &ui.showPreferences},
        {kKeysTitle, &ui.keys.shown},
        {kCheatSheetTitle, &ui.keys.cheatSheet},
        {kRecoveryTitle, &ui.recovery.shown},
        {kAboutTitle, &ui.showAbout},
        {kAnomaliesTitle, &ui.showAnom},
        {kSoundsTitle, &ui.showSounds},
        {kGroundTitle, &ui.showGround},
        {kGameViewTitle, &test.renderer.gameView.shown},
    };
    for (const FloatingWindow& window : windows) {
        *window.shown = false;
        settle(test);
        move_away(window.title);
        show_window(*window.shown, window.title);
        settle(test);
        check(test, shown_whole(ImGui::FindWindowByName(window.title)),
              window_id(window.title) + ": comes up unfolded, inside the work area and in front");
        *window.shown = false;
    }
    settle(test);
    ImGuiWindow* port = ImGui::FindWindowByName(kPortTitle);
    show_window(ui.showPort, kPortTitle);
    settle(test);
    float width = port->SizeFull.x;
    ImGui::SetWindowPos(port, {kTestWidth - width / 2, 200});
    settle(test);
    check(test, inside_work_area(port) && port->SizeFull.x == width,
          "a floating window pushed half off the editor moves back in whole, its size kept");
    ui.showPort = false;
    settle(test);
}

// A docked window asked for again: its tab is chosen, and a drawer folded to its tab bar opens.
static void test_docked_windows(WindowTest& test) {
    UiState& ui = test.ui;
    ui.browser.shown = true;
    show_window(ui.showLog, kLogTitle);
    settle(test);
    ImGuiWindow* log = ImGui::FindWindowByName(kLogTitle);
    ImGuiWindow* browser = ImGui::FindWindowByName(kBrowserTitle);
    ImGui::FocusWindow(browser);  // the browser's tab in front of the log's
    settle(test);
    check(test, log && log->DockIsActive && !log->DockTabIsVisible, "the log open behind the asset browser's tab");
    show_window(ui.showLog, kLogTitle);
    settle(test);
    check(test, log && log->DockTabIsVisible && GImGui->NavWindow == log,
          "Show the log: its tab is chosen and focused");
    ImGuiDockNode* drawer = log ? log->DockNode : nullptr;
    if (drawer) {
        drawer->Size.y = drawer->SizeRef.y = ImGui::GetFrameHeight();  // folded to its tab bar
        drawer->WantLockSizeOnce = true;
        ImGui::FocusWindow(browser);
        settle(test);
        show_window(ui.showLog, kLogTitle);
        settle(test);
    }
    check(test, drawer && log->DockTabIsVisible && drawer->Size.y > 4 * ImGui::GetFrameHeight(),
          "Show the log in a folded drawer: the drawer opens");
    ui.showLog = false;
    settle(test);
}

int cli_window_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    WindowTest test{editor, renderer, ui};
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    // The owner's game folder: no test copy and no 0.47 folder yet.
    editor.settings.workspaces = {Workspace{"offscreen check", editor.settings.game069.u8string()}};
    editor.settings.wsOpen = 0;
    editor.settings.playIntroSeen = true;
    check(test, opened, "open " + args.project);
    if (opened) {
        start_offscreen_ui(editor, renderer, ui);
        ensure_commands(editor, ui);
        ImGui::LoadIniSettingsFromMemory(kOldLayout);
        settle(test);
        test_bake_window(test);
        test_floating_windows(test);
        test_docked_windows(test);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
