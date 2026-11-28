#include "ui/ui.h"
#include "app/editor.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/sounds.h"
#include "project/new_project.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "tools/asset_import.h"
#include "tools/edit_tools.h"
#include "tools/terrain_sculpt.h"
#include "tools/viewport.h"

#ifndef VOSTOK_RELEASE
// Writes what was tried live into theme.ini.
static void ui_style_editor(UiState& ui) {
    if (ImGui::Begin("ImGui style editor", &ui.showStyleEditor))
        ImGui::ShowStyleEditor();
    ImGui::End();
}
#endif

void draw_ui(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGuiIO& io = ImGui::GetIO();
    keep_windows_reachable();  // before any window is drawn, so this frame shows them where they are kept
    ensure_commands(editor, ui);
    sync_sel(editor);
    snd_audition_update(editor.vfs, editor.sounds, renderer.cam.pos, renderer.cam.yaw);  // heard from the camera
    // The bars first: the dock space fills what they leave; the 3D view shows through its empty middle (and gets its
    // mouse input there).
    ui_menu_bar(editor, renderer, ui);
    ui_toolbar(editor, renderer, ui);
    ui_status_bar(editor, ui);
    ui_dock_space(ui);
    ui_empty_view(editor, ui);
    ui_shortcuts(editor, renderer, ui);
    ui_viewport_menu(editor, renderer, ui);
    // Only the Game folders window until a game folder is open.
    float displayWidth = io.DisplaySize.x, displayHeight = io.DisplaySize.y;
    float top = ImGui::GetMainViewport()->WorkPos.y;  // below the menus and the toolbar
    if (editor.settings.wsOpen < 0) {
        ui.showWorkspaces = true;
        ui_workspaces(editor, renderer, ui);
        ui_recovery(editor, renderer, ui);  // also before a game folder is open: it opens the autosave's
        ui_command_palette(editor, renderer, ui);
        ui_toasts(editor.log, ui);
        theme::draw_touches();  // as at the end
        return;
    }  // nothing else until a game folder is open
    if (editor.project.loaded) {
        ui_gameview(renderer, displayWidth, top);
        ui_anomalies(editor, renderer, ui, displayWidth, top);
        ui_sounds(editor, renderer, ui, top);
        ui_import(editor, renderer, ui, displayWidth, top);
        ui_probe_bake_run(editor, renderer, ui);
        ui_ground(editor, renderer, ui, top);
        ui_play_intro(editor, ui, displayWidth, top);
        ui_history(editor, renderer, ui);
    }
    ui_bake(editor, renderer, ui, displayWidth, top);  // also without a map: a play test may still run
    ui_new_project(editor, renderer, ui, displayWidth, top);
    ui_outliner(editor, renderer, ui, displayHeight, top);
    ui_inspector(editor, renderer, ui, displayWidth, displayHeight, top);
    ui_lighting(editor, renderer, ui, displayWidth, displayHeight, top);
    ui_browser(editor, renderer, ui);
    ui_prefab_window(editor, renderer, ui);
    ui_open_project(editor, renderer, ui);
    ui_meshes047(editor, renderer, ui);
    ui_port(editor, renderer, ui);
    ui_lighting_check(editor.project, editor.vfs, editor.log, ui);
    ui_log(editor.log, ui);
    ui_keybindings(editor, renderer, ui);
    ui_cheat_sheet(editor, ui);
    ui_preferences(editor, ui);
    DEV_DEFAULT(if (ui.showDemo) ImGui::ShowDemoWindow(&ui.showDemo);)
    DEV_DEFAULT(if (ui.showStyleEditor) ui_style_editor(ui);)
    ui_workspaces(editor, renderer, ui);  // last: on top of the panels
    ui_recovery(editor, renderer, ui);
    ui_command_palette(editor, renderer, ui);
    ui_about(ui);
    ui_unsaved_prompt(editor, ui);
    ui_toasts(editor.log, ui);
    theme::draw_touches();  // last: every window is drawn
}
