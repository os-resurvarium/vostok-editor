#include "project/workspace.h"
#include "app/editor.h"
#include "core/settings.h"
#include "game/sounds.h"
#include "project/autosave.h"
#include "project/lists.h"
#include "project/pipeline.h"
#include "project/prefabs.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/textures.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

static void unload_assets(Editor& editor, Renderer& renderer) {
    release_assets(renderer);
    thumb_clear(renderer);
    preview_release(renderer, renderer.preview);
    preview_release(renderer, renderer.materialPreview);
    particle_preview_release(renderer.particlePreview);
    texture_preview_release(renderer.texturePreview);
    wave_clear(editor.waves);
    snd_stop(editor.sounds);
    renderer.particles.runs.clear();
    renderer.particles.effects.clear();  // their textures went with release_assets
    editor.mapUses.stop();
    editor.projects.clear();
    editor.variants.clear();
}
bool open_workspace(Editor& editor, Renderer& renderer, UiState& ui, int index) {
    Workspace& workspace = editor.settings.workspaces[index];
    std::string game = game_folder_of(workspace.game);
    if (game.empty()) {
        editor.settings.wsError = "No resources.NN.db archives in " + workspace.game;
        return false;
    }
    workspace.game = game;
    unload_assets(editor, renderer);
    editor.vfs.reset();
    editor.vfs047.reset();
    editor.project = Project{};
    editor.sel = {};
    editor.settings.overlay = ws_data(editor.settings, workspace) / "overlay";
    editor.vfs.overlay = editor.settings.overlay;
    editor.settings.game047 = fs::u8path(workspace.reference);
    std::string err;
    if (!editor.vfs.open(fs::u8path(workspace.game), err)) {
        editor.settings.wsError = err;
        editor.settings.wsOpen = -1;
        return false;
    }
    editor.settings.wsOpen = index;
    editor.settings.lastWs = workspace.name;
    editor.settings.wsError.clear();
    save_settings(editor.settings);
    scan_lists(editor);
    open_library(editor);  // here, not in the asset browser's first frame: making the starter library takes 40 ms
    if (!editor.settings.headless)
        session_note_data(editor.settings, ws_data(editor.settings, workspace));  // whose autosaves a crash offers
    ui.showWorkspaces = false;
    show_window(ui.showOpen, kOpenProjectTitle);
    editor.log.status = workspace.name + ": " + std::to_string(editor.vfs.files.size()) + " game files, " +
                        std::to_string(editor.projects.size()) + " maps";
    return true;
}
