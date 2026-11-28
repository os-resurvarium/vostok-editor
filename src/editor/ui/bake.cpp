#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/bake.h"
#include "project/lists.h"
#include "project/pipeline.h"
#include "render/renderer.h"
#include "ui/task_widgets.h"
#include "ui/panel_titles.h"

// Pixels at 100 %.
static constexpr float kBakeWidth = 760;
static constexpr float kIntroWidth = 640;
static constexpr float kTextInset = 20;
static constexpr float kBakeTop = 80;
static constexpr float kIntroTop = 120;

static void setup_warnings() {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::WARN));
    theme::hazard_bar();
    theme::warning("WARNING - read before you continue");
    ImGui::TextWrapped("1. Everything in the test copy folder belongs to Bake. Files there are created, replaced and "
                       "deleted, and the survarium.exe in it is modified. This cannot be undone.");
    ImGui::TextWrapped("2. Choose a new, empty folder. NEVER choose a folder that holds a game installation or "
                       "anything else you want to keep.");
    ImGui::TextWrapped(
        "3. On the same drive as the game, the big archives of the test copy are links to your game's own files (no "
        "extra disk space). Because of that, never let an updater, a repair function or any other tool change files "
        "inside the test copy: a change to a linked archive changes your game's archive too, and that is irreversible. "
        "On another drive the archives are copied instead and need the full disk space.");
    ImGui::TextWrapped("4. Run the test copy only against a local or private server.");
    ImGui::PopStyleColor();
}
static void setup_section(Editor& editor, Renderer& renderer, UiState& ui) {
    Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    ImGui::TextWrapped(
        "Bake builds a separate, playable copy of the game with your edits. Your game folder is not changed:");
    ImGui::TextDisabled("    %s", workspace.game.c_str());
    ImGui::Spacing();
    ImGui::TextUnformatted("Folder for the test copy:");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Browse...").x - theme::px(24));
    ImGui::InputText("##bakedir", &ui.bakeDir);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##bakedir"))
        pick_path(renderer.window, ui.bakeDir, true);
    ImGui::Spacing();
    setup_warnings();
    // A folder with files Bake did not make needs the user's explicit agreement.
    std::string problem = test_copy_problem(workspace.game, ui.bakeDir);
    bool hasForeignFiles = problem.empty() && test_copy_has_files(ui.bakeDir) && !test_copy_marked(ui.bakeDir);
    if (!problem.empty())
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s.", problem.c_str());
    if (hasForeignFiles) {
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT),
                           "This folder already holds files that Bake did not put there. They can be overwritten.");
        ImGui::Checkbox("I understand: files in this folder may be overwritten and I do not need them", &ui.bakeAgree);
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!problem.empty() || (hasForeignFiles && !ui.bakeAgree) || editor.jobs.running);
    if (theme::primary_button("Create the test copy here and bake")) {
        std::string writeProblem = write_test_copy_marker(ui.bakeDir);
        if (!writeProblem.empty())
            ui.bakeRefusal = {"Bake cannot write into the folder " + ui.bakeDir + " (" + writeProblem +
                                  "). Choose a folder you can write to, for example a new one in your Documents.",
                              BakeFix::None};
        else {
            workspace.install = ui.bakeDir;
            save_settings(editor.settings);
            ui.bakeSetup = false;
            start_bake(editor, ui);
        }
    }
    ImGui::EndDisabled();
}
// Why the last Bake or Play could not start, with a button to the place of the fix.
static void refusal_section(Editor& editor, UiState& ui) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::ERROR_TEXT));
    ImGui::TextWrapped("%s  Cannot start. %s", ICON_LC_CIRCLE_X, ui.bakeRefusal.reason.c_str());
    ImGui::PopStyleColor();
    BakeFix fix = ui.bakeRefusal.fix;
    if (fix == BakeFix::GameFolders && theme::primary_button("Open Game folders"))
        show_window(ui.showWorkspaces, kWorkspacesTitle);
    if (fix == BakeFix::OpenProject && theme::primary_button("Open project...")) {
        show_window(ui.showOpen, kOpenProjectTitle);
        scan_lists(editor);
    }
    if (fix == BakeFix::ShowLog && theme::primary_button("Show the log"))
        show_window(ui.showLog, kLogTitle);
    if (fix == BakeFix::Preferences) {
        if (theme::primary_button("Open Preferences"))
            show_window(ui.showPreferences, kPreferencesTitle);
        ImGui::SameLine();
        if (ImGui::Button("Check again")) {
            ui.bakeRefusal = bake_refusal(bake_facts(editor), ui.bakeRefusal.play);
            if (ui.bakeRefusal.reason.empty())
                editor.log.status = "Python found: Bake can start";
        }
    }
    if (fix != BakeFix::None)
        ImGui::SameLine();
    if (ImGui::Button("Dismiss##refusal"))
        ui.bakeRefusal = {};
    ImGui::Spacing();
}
static void bake_section(Editor& editor, UiState& ui, const Task& task) {
    theme::section_header(task.name.c_str());
    ui_task_stages(task);
    bool showTimes = !editor.settings.headless;
    if (task.state == TaskState::Running) {
        ui_task_bar(task, ImGui::GetContentRegionAvail().x, showTimes);
        ImGui::BeginDisabled(task.cancelRequested);
        if (ImGui::Button(task.cancelRequested ? "Cancelling ..." : "Cancel"))
            cancel_bake(editor);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("a cancelled bake leaves the test copy as it was");
        return;
    }
    if (task.state == TaskState::Failed) {
        ui_task_failure(task);
        if (ImGui::Button("Show the log"))
            show_window(ui.showLog, kLogTitle);
        ImGui::SameLine();
        if (ImGui::Button("Dismiss"))
            task_dismiss(editor.tasks, task.id);
        return;
    }
    ImGui::TextColored(theme::vec(task.state == TaskState::Done ? theme::OK : theme::TEXT_2), "%s  %s", task_icon(task),
                       task_result_text(task, showTimes).c_str());
}
static void play_section(Editor& editor, const Task& task) {
    theme::section_header(task.name.c_str());
    ui_task_stages(task);
    if (task.state == TaskState::Running) {
        ui_task_bar(task, ImGui::GetContentRegionAvail().x, !editor.settings.headless);
        if (ImGui::Button(task.cancelRequested ? "Stopping ..." : "Stop the game"))
            stop_play_test(editor);
        ImGui::SameLine();
        ImGui::TextDisabled("ends only the game and the server this play test started");
    } else if (task.state == TaskState::Failed)
        ui_task_failure(task);
    else
        ImGui::TextDisabled("%s  %s", task_icon(task), task_result_text(task, !editor.settings.headless).c_str());
}
static void header_section(Editor& editor, UiState& ui) {
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    ImGui::TextDisabled("Test copy:");
    ImGui::SameLine();
    ImGui::PushFont(theme::font(theme::FONT_MONO));
    ImGui::TextUnformatted(workspace.install.empty() ? "(not set up yet)" : workspace.install.c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    if (ImGui::SmallButton(ui.bakeSetup ? "Close setup" : "Change folder..."))
        ui.bakeSetup = !ui.bakeSetup;
    ImGui::BeginDisabled(editor.jobs.running || !editor.project.loaded);
    if (ImGui::Button(ICON_LC_HAMMER "  Bake (F7)"))
        request_bake(editor, ui);
    ImGui::SameLine();
    if (ImGui::Button(ICON_LC_PLAY "  Bake and play (F8)"))
        request_play(editor, ui);
    ImGui::EndDisabled();
}

static void progress_sections(Editor& editor, Renderer& renderer, UiState& ui) {
    const Workspace& workspace = editor.settings.workspaces[editor.settings.wsOpen];
    header_section(editor, ui);
    if (ui.bakeSetup || !test_copy_marked(workspace.install))
        setup_section(editor, renderer, ui);
    std::optional<Task> bake = task_latest(editor.tasks, "bake"), play = task_latest(editor.tasks, "play");
    if (bake)
        bake_section(editor, ui, *bake);
    if (play && (!bake || play->id > bake->id))
        play_section(editor, *play);
    if (!bake && !play && !ui.bakeSetup && test_copy_marked(workspace.install))
        ImGui::TextDisabled("No bake yet in this session.");
}

// A refusal first; then the setup until the test copy is marked (or when the folder is changed), else the last
// bake and play test.
void ui_bake(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float top) {
    bool refused = !ui.bakeRefusal.reason.empty();
    if (!ui.showBake || (editor.settings.wsOpen < 0 && !refused))
        return;
    float width = theme::px(kBakeWidth), textWidth = theme::px(kBakeWidth - kTextInset);
    ImGui::SetNextWindowPos({displayWidth / 2 - width / 2, top + theme::px(kBakeTop)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({width, 0}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kBakeTitle, &ui.showBake, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
    if (refused)
        refusal_section(editor, ui);
    if (editor.settings.wsOpen >= 0)
        progress_sections(editor, renderer, ui);
    ImGui::Dummy({textWidth, 0});
    ImGui::PopTextWrapPos();
    ImGui::End();
    if (!ui.showBake)
        ui.bakeRefusal = {};  // closed: the next opening starts without an old reason
}

// Shown once, in place of a question before every one; File > Preferences brings it back.
void ui_play_intro(Editor& editor, UiState& ui, float displayWidth, float top) {
    if (!ui.showPlayIntro)
        return;
    float width = theme::px(kIntroWidth);
    ImGui::SetNextWindowPos({displayWidth / 2 - width / 2, top + theme::px(kIntroTop)}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize({width, 0}, ImGuiCond_Appearing);
    ImGuiWindowFlags flags =
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse;
    if (!ImGui::Begin(kPlayIntroTitle, &ui.showPlayIntro, flags)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + theme::px(kIntroWidth - kTextInset));
    theme::section_header("What Bake and play does");
    ImGui::TextWrapped("1. Saves the map and bakes every saved edit into the test copy: a separate copy of the game "
                       "(your game folder is never changed).");
    ImGui::TextWrapped("2. Starts a small server on this PC only (127.0.0.1) and the test copy's game. The login is "
                       "skipped and %s opens in a match without a time limit.",
                       editor.project.name.c_str());
    ImGui::TextWrapped("3. The button in the toolbar shows each stage. While the game runs it reads STOP: it ends that "
                       "game and its server, nothing else. Closing the game ends the play test too.");
    ImGui::TextWrapped(
        "4. A bake can be cancelled at any time before it delivers; the test copy then stays as it was.");
    ImGui::Spacing();
    ImGui::Checkbox("Don't explain this again", &ui.playIntroHide);
    bool play = theme::primary_button(ICON_LC_PLAY "  Bake and play");
    ImGui::SameLine();
    bool later = ImGui::Button("Not now");
    ImGui::PopTextWrapPos();
    ImGui::End();
    if (!play && !later)
        return;
    ui.showPlayIntro = false;
    if (ui.playIntroHide && !editor.settings.playIntroSeen) {
        editor.settings.playIntroSeen = true;
        if (!editor.settings.headless)
            save_settings(editor.settings);
    }
    if (play)
        request_bake(editor, ui, true);
}
