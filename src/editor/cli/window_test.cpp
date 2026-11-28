// Headless --window-test: windows a user opens come up whole and in front, wherever an old layout left them, and the
// popups close as in any studio (a click outside, the opener again, Escape). Mouse and keys are ImGui events.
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
    fs::path scratch;  // files the tests make (not compared)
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

static ImGuiWindow* open_popup(ImGuiID id) {
    for (const ImGuiPopupData& popup : GImGui->OpenPopupStack)
        if (popup.PopupId == id)
            return popup.Window;
    return nullptr;
}
// The status bar's task list: opens above its button, stays inside the window at a steady width, and closes on a
// click outside, a click on the button and Escape, without Escape reaching the editor.
static void test_task_list(WindowTest& test) {
    Editor& editor = test.editor;
    ImGuiWindow* status = ImGui::FindWindowByName("##status");
    ImGuiID listId = status->GetID("##tasks");
    ImVec2 button;
    float right = 0;
    check(test, find_item(test, "##status", "##task area", row_middle("##status"), button, right),
          "the status bar's task button found");
    // Tasks with long lines: their rows must not widen the list from frame to frame.
    int running = task_begin(editor.tasks, "tool", "Port level_01/day_ctp_v2 with a long name", "converting", true);
    int failed = task_begin(editor.tasks, "bake", "Bake test/map", "validate", true);
    task_end(editor.tasks, failed, TaskState::Failed,
             "the map project is not a binary config file (damaged?), and this reason is long enough to wrap twice "
             "in the list",
             "projects/test/broken/client_project", "Open the map in the editor and save it again");
    click(test, button);
    ImGuiWindow* list = open_popup(listId);
    check(test, list != nullptr, "a click on the button opens the task list");
    if (list) {
        float width = list->Size.x;
        for (int step = 0; step < 120; step++)
            frame(test, test.rest);
        float fontSize = ImGui::GetFontSize();
        check(test, list->Size.x == width, "its width stays the same over 120 frames");
        check(test, width >= 18 * fontSize && width <= 32 * fontSize, "its width is 18 to 32 letters");
        check(test, fabsf(list->Pos.x + list->Size.x - right - 1) <= 2,
              "its right edge lines up with the task button's");
        check(test, list->Pos.y + list->Size.y <= status->Pos.y && list->Pos.y >= work_area().Min.y,
              "it opens above the status bar, below the toolbar");
        const UINT narrowWidth = 360;
        for (int step = 0; step < 3; step++)
            draw_ui_input_frame(editor, test.renderer, test.ui, narrowWidth, kTestHeight, test.rest, false);
        check(test, list->Pos.x >= 0 && list->Pos.x + list->Size.x <= narrowWidth,
              "in a window narrower than the list it stays inside the window");
        settle(test);
    }
    click(test, button);
    check(test, open_popup(listId) == nullptr, "a click on the button while open closes it");
    click(test, button);
    Sel selected = editor.sel;
    press(test, ImGuiKey_Escape);
    check(test, open_popup(listId) == nullptr, "Escape closes it");
    check(test, editor.sel.list == selected.list && editor.sel.index == selected.index,
          "Escape closing the list does nothing else (the selection stays)");
    click(test, button);
    click(test, test.rest);
    check(test, open_popup(listId) == nullptr, "a click in the 3D view closes it");
    click(test, button);
    const ImGuiWindow* outliner = ImGui::FindWindowByName(kOutlinerTitle);
    click(test, {outliner->Pos.x + outliner->Size.x / 2, outliner->Pos.y + outliner->Size.y - 20});
    check(test, open_popup(listId) == nullptr, "a click in another panel closes it");
    task_end(editor.tasks, running, TaskState::Done);
    {
        std::lock_guard<std::mutex> lock(editor.tasks.mutex);
        editor.tasks.list.clear();
    }
    settle(test);
}

// Ctrl+K lists a command that cannot run greyed, with its reason; Enter on it does nothing and keeps the list open.
static void test_palette_disabled(WindowTest& test) {
    UiState& ui = test.ui;
    open_palette(ui);
    ui.palette.query = "Redo";
    settle(test);
    int redo = -1;
    for (int index = 0; index < (int)ui.palette.results.size(); index++)
        if (ui.palette.results[index].label == "Redo")
            redo = index;
    check(test, redo >= 0 && ui.palette.results[redo].disabled == "nothing to redo",
          "Ctrl+K: Redo with nothing to redo is listed with its reason");
    ui.palette.selected = std::max(redo, 0);
    int done = test.editor.project.history.done;
    press(test, ImGuiKey_Enter);
    check(test, ui.palette.open && test.editor.project.history.done == done,
          "Enter on it does nothing; the palette stays open");
    press(test, ImGuiKey_Escape);
    check(test, !ui.palette.open, "Escape closes the palette");
    bool fog = test.renderer.view.fog;
    open_palette(ui);
    ui.palette.query = "Fog";
    settle(test);
    press(test, ImGuiKey_Enter);
    check(test, !ui.palette.open && test.renderer.view.fog != fog, "Enter runs the first command (Fog) and closes it");
    test.renderer.view.fog = fog;
}

static const char* const kUnsavedTitle = "Unsaved changes###unsaved";
static bool unsaved_question_open() {
    const ImGuiWindow* top = GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack.back().Window;
    return top && strcmp(top->Name, kUnsavedTitle) == 0;
}
// A click on one of the question's buttons (its last row).
static bool answer_unsaved(WindowTest& test, const char* button) {
    const ImGuiWindow* question = ImGui::FindWindowByName(kUnsavedTitle);
    if (!question)
        return false;
    float row = question->Pos.y + question->Size.y - question->WindowPadding.y - ImGui::GetFrameHeight() / 2;
    ImVec2 at;
    float right = 0;
    if (!find_item(test, kUnsavedTitle, button, row, at, right))
        return false;
    click(test, at);
    return true;
}
// Pumps the window's messages as the editor's loop does (Windows makes WM_QUIT only once the queue is empty); the
// quit is taken, so the test goes on.
static bool quit_posted() {
    bool quit = false;
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        quit |= message.message == WM_QUIT;
        DispatchMessageW(&message);
    }
    return quit;
}
// The window's close message as Windows sends it (File > Exit posts it): through the editor's window procedure.
static void deliver_close(WindowTest& test) {
    MSG message;
    while (PeekMessageW(&message, test.renderer.window, WM_CLOSE, WM_CLOSE, PM_REMOVE))
        DispatchMessageW(&message);
    settle(test);
}
// Every action that replaces or closes a map with unsaved changes asks Save / Don't save / Cancel first.
static void test_unsaved_question(WindowTest& test, const std::string& map) {
    Editor& editor = test.editor;
    UiState& ui = test.ui;
    CommandContext context{editor, test.renderer, ui};
    editor.project.dirty = true;
    run_command(ui.commands, find_command(ui.commands, "file.exit"), context);
    deliver_close(test);
    check(test, unsaved_question_open() && !quit_posted(), "File > Exit with unsaved changes asks first");
    check(test, answer_unsaved(test, "Cancel") && !unsaved_question_open() && !quit_posted() &&
                    editor.project.loaded && editor.project.dirty,
          "Cancel: the editor stays, the changes too");
    PostMessageW(test.renderer.window, WM_CLOSE, 0, 0);
    deliver_close(test);
    check(test, unsaved_question_open(), "the window's close box asks the same question");
    check(test, answer_unsaved(test, "Don't save") && !unsaved_question_open() && quit_posted(),
          "Don't save: the editor quits");
    // A Save that fails keeps the map and its changes, says why in an error toast, and does not quit.
    fs::path overlay = editor.settings.overlay;
    editor.settings.overlay = test.scratch / "not a folder";
    std::ofstream(editor.settings.overlay) << "a file where the overlay folder would be";
    ui.toasts.clear();
    request_quit(editor, ui);
    settle(test);
    check(test, answer_unsaved(test, "Save") && !quit_posted() && editor.project.dirty,
          "Save that fails: the editor stays with the unsaved changes");
    editor.settings.overlay = overlay;
    settle(test);
    const ImGuiWindow* toast = ImGui::FindWindowByName("##toast0");
    check(test, ui.toasts.size() == 1 && ui.toasts[0].text.rfind("Cannot save " + map + ": ", 0) == 0,
          "the failed save shows an error toast with the reason");
    check(test, toast && toast->Active && inside_work_area(toast), "the toast is drawn inside the work area");
    ui.toasts.clear();
    request_open_map(editor, test.renderer, ui, map);
    settle(test);
    check(test, unsaved_question_open() && editor.project.dirty, "opening a map asks first; the map stays meanwhile");
    check(test, answer_unsaved(test, "Don't save") && editor.project.loaded && !editor.project.dirty,
          "Don't save: the map opens without the changes");
    editor.project.dirty = true;
    CommandContext newContext{editor, test.renderer, ui};
    run_command(ui.commands, find_command(ui.commands, "file.new"), newContext);
    settle(test);
    check(test, unsaved_question_open() && !ui.showNew, "New map asks before its dialog opens");
    check(test, answer_unsaved(test, "Cancel") && !ui.showNew && editor.project.dirty,
          "Cancel: no New map dialog, the changes stay");
    editor.project.dirty = false;
    request_quit(editor, ui);
    check(test, !unsaved_question_open() && quit_posted(), "without unsaved changes the editor quits at once");
    settle(test);
}

// Menus and the toolbar's popups close on Escape too.
static void test_menus_escape(WindowTest& test) {
    ImGuiWindow* menuBar = ImGui::FindWindowByName("##MainMenuBar");
    ImVec2 file;
    float right = 0;
    bool found = false;
    if (menuBar) {
        ImGuiID bar = menuBar->GetID("##menubar");
        ImGuiID item = ImHashStr("File", 0, bar);
        for (float x = 2; x < 200 && !found; x += 2) {
            frame(test, {x, menuBar->Pos.y + menuBar->Size.y / 2});
            found = GImGui->HoveredId == item;
            file = {x + 4, menuBar->Pos.y + menuBar->Size.y / 2};
        }
    }
    check(test, found, "the File menu found");
    click(test, file);
    check(test, GImGui->OpenPopupStack.Size == 1, "a click on File opens its menu");
    press(test, ImGuiKey_Escape);
    check(test, GImGui->OpenPopupStack.Size == 0, "Escape closes the menu");
    ImVec2 options;
    check(test, find_item(test, "##toolbar", "tool options", row_middle("##toolbar"), options, right),
          "the toolbar's tool options button found");
    click(test, options);
    check(test, GImGui->OpenPopupStack.Size == 1, "the tool options open");
    click(test, options);
    check(test, GImGui->OpenPopupStack.Size == 0, "a click on their button closes them");
    click(test, options);
    press(test, ImGuiKey_Escape);
    check(test, GImGui->OpenPopupStack.Size == 0, "Escape closes them");
}

int cli_window_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    WindowTest test{editor, renderer, ui};
    test.scratch = args.out.parent_path() / "window_test_data";
    std::error_code error;
    fs::create_directories(test.scratch, error);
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
        test_task_list(test);
        test_menus_escape(test);
        test_palette_disabled(test);
        test_unsaved_question(test, args.project);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
