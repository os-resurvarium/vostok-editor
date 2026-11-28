// Every menu command, keyboard shortcut and palette command is declared here once.
#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/align.h"
#include "project/bake.h"
#include "project/bookmarks.h"
#include "project/decals.h"
#include "project/edits.h"
#include "project/import047.h"
#include "project/lists.h"
#include "project/new_project.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "project/value_clipboard.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"
#include "ui/panel_titles.h"

static const wchar_t* const kReadmeUrl = L"https://github.com/os-resurvarium/vostok-editor#readme";

using Flag = std::function<bool&(CommandContext&)>;
using Test = std::function<bool(CommandContext&)>;

static CommandSpec command(const char* id, const char* name, const char* group, ImGuiKeyChord key,
                           std::function<void(CommandContext&)> run, Test enabled = {}) {
    CommandSpec spec;
    spec.id = id;
    spec.name = name;
    spec.group = group;
    spec.defaultKey = key;
    spec.run = std::move(run);
    spec.enabled = std::move(enabled);
    return spec;
}
static CommandSpec toggle(const char* id, const char* name, const char* group, Flag flag, ImGuiKeyChord key = 0,
                          Test enabled = {}) {
    CommandSpec spec = command(
        id, name, group, key,
        [flag](CommandContext& context) {
            bool& value = flag(context);
            value = !value;
        },
        std::move(enabled));
    spec.checked = [flag](CommandContext& context) {
        return flag(context);
    };
    return spec;
}
// gizmo -1: the gizmo stays.
static CommandSpec tool_command(const char* id, const char* name, int tool, int gizmo = -1, ImGuiKeyChord key = 0) {
    CommandSpec spec = command(id, name, "Tools", key, [tool, gizmo](CommandContext& context) {
        EditTools& tools = context.editor.tools;
        if (tool == T_MEASURE || tools.tool == T_MEASURE)
            tools.measure.points.clear();
        tools.tool = tool;
        if (gizmo >= 0)
            tools.gizmo = gizmo;
    });
    spec.checked = [tool, gizmo](CommandContext& context) {
        const EditTools& tools = context.editor.tools;
        return tools.tool == tool && (gizmo < 0 || tools.gizmo == gizmo);
    };
    return spec;
}
static bool folder_open(CommandContext& context) {
    return context.editor.settings.wsOpen >= 0;
}
static bool map_open(CommandContext& context) {
    return context.editor.project.loaded;
}
static bool has_selection(CommandContext& context) {
    return context.editor.sel.valid();
}

// Where the mouse points in the 3D view, else where the view centre's ray hits (10 m ahead when it hits nothing).
static void paste_objects(CommandContext& context) {
    Editor& editor = context.editor;
    Renderer& renderer = context.renderer;
    ImGuiIO& io = ImGui::GetIO();
    XMVECTOR rayOrigin = XMLoadFloat3(&renderer.cam.pos);
    XMVECTOR rayDir = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                                  cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
    float ahead = 10;
    if (!io.WantCaptureMouse) {
        ray_from_mouse(renderer, io.MousePos.x, io.MousePos.y, rayOrigin, rayDir);
        ahead = 15;
    }
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    XMFLOAT3 at;
    if (hit.inst >= 0)
        at = hit.point;
    else
        XMStoreFloat3(&at, rayOrigin + rayDir * ahead);
    paste_at(editor, renderer, at);
}
static void show_open_window(CommandContext& context) {
    show_window(context.ui.showOpen, kOpenProjectTitle);
    scan_lists(context.editor);
}

static void add_file_commands(CommandRegistry& registry) {
    add_command(registry, command("file.game_folders", "Game folders...", "File", 0, [](CommandContext& context) {
                    show_window(context.ui.showWorkspaces, kWorkspacesTitle);
                }));
    add_command(registry,
                command(
                    "file.new", "New map...", "File", ImGuiMod_Ctrl | ImGuiKey_N,
                    [](CommandContext& context) { request_new_project(context.editor, context.ui); },
                    [](CommandContext& context) { return folder_open(context) && !context.editor.jobs.running; }));
    add_command(registry, command("file.open", "Open map...", "File", ImGuiMod_Ctrl | ImGuiKey_O, show_open_window,
                                  folder_open));
    add_command(registry,
                command(
                    "file.recover", "Recover autosave...", "File", 0,
                    [](CommandContext& context) { open_recovery(context.editor, context.ui, false); }, folder_open));
    add_command(registry, command(
                              "file.save", "Save", "File", ImGuiMod_Ctrl | ImGuiKey_S,
                              [](CommandContext& context) { save_project(context.editor); }, map_open));
    add_command(registry, command(
                              "file.bake", "Save + bake into test copy", "File", ImGuiKey_F7,
                              [](CommandContext& context) { request_bake(context.editor, context.ui); }, folder_open));
    add_command(registry, command(
                              "file.play", "Save + bake + play in a local match", "File", ImGuiKey_F8,
                              [](CommandContext& context) { request_play(context.editor, context.ui); }, folder_open));
    add_command(registry,
                command(
                    "file.cancel_bake", "Cancel the bake (the test copy stays as it was)", "File",
                    ImGuiMod_Shift | ImGuiKey_F7, [](CommandContext& context) { cancel_bake(context.editor); },
                    [](CommandContext& context) { return bake_running(context.editor); }));
    add_command(registry,
                command(
                    "file.stop_play", "Stop the play test (its game and server)", "File", ImGuiMod_Shift | ImGuiKey_F8,
                    [](CommandContext& context) { stop_play_test(context.editor); },
                    [](CommandContext& context) { return play_running(context.editor); }));
    add_command(registry, command(
                              "file.bake_window", "Bake window (test copy, progress, last result)", "File", 0,
                              [](CommandContext& context) {
                                  show_window(context.ui.showBake, kBakeTitle);
                                  context.ui.bakeSetup = false;
                              },
                              folder_open));
    add_command(registry, toggle("file.preferences", "Preferences (interface scale, autosave)...", "File",
                                 [](CommandContext& context) -> bool& { return context.ui.showPreferences; }));
    // As the window's close box: through the unsaved-changes question.
    add_command(registry, command("file.exit", "Exit", "File", 0, [](CommandContext& context) {
                    PostMessageW(context.renderer.window, WM_CLOSE, 0, 0);
                }));
}

static void add_edit_commands(CommandRegistry& registry) {
    CommandSpec undoSpec = command(
        "edit.undo", "Undo", "Edit", ImGuiMod_Ctrl | ImGuiKey_Z,
        [](CommandContext& context) { undo(context.editor, context.renderer); },
        [](CommandContext& context) { return can_undo(context.editor.project); });
    undoSpec.repeats = true;
    add_command(registry, undoSpec);
    CommandSpec redoSpec = command(
        "edit.redo", "Redo", "Edit", ImGuiMod_Ctrl | ImGuiKey_Y,
        [](CommandContext& context) { redo(context.editor, context.renderer); },
        [](CommandContext& context) { return can_redo(context.editor.project); });
    redoSpec.repeats = true;
    add_command(registry, redoSpec);
    add_command(registry, toggle("edit.history", "Undo history", "Edit",
                                 [](CommandContext& context) -> bool& { return context.ui.showHistory; }));
    add_command(registry, command(
                              "edit.copy", "Copy", "Edit", ImGuiMod_Ctrl | ImGuiKey_C,
                              [](CommandContext& context) { copy_sel(context.editor); }, has_selection));
    add_command(registry, command("edit.paste", "Paste (at the mouse, or the view centre)", "Edit",
                                  ImGuiMod_Ctrl | ImGuiKey_V, paste_objects, [](CommandContext& context) {
                                      return !context.editor.tools.clip.empty() && map_open(context);
                                  }));
    add_command(registry,
                command(
                    "edit.duplicate", "Duplicate", "Edit", ImGuiMod_Ctrl | ImGuiKey_D,
                    [](CommandContext& context) { duplicate_sel(context.editor, context.renderer); }, has_selection));
    add_command(registry,
                command(
                    "edit.delete", "Delete", "Edit", ImGuiKey_Delete,
                    [](CommandContext& context) { delete_sel(context.editor, context.renderer); }, has_selection));
    add_command(registry,
                command(
                    "edit.drop", "Drop to ground", "Edit", ImGuiKey_End,
                    [](CommandContext& context) { drop_to_ground(context.editor, context.renderer); }, has_selection));
    add_command(registry, command(
                              "edit.copy_values", "Copy values", "Edit", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_C,
                              [](CommandContext& context) { copy_selected_values(context.editor); }, has_selection));
    add_command(registry, command(
                              "edit.paste_values", "Paste values", "Edit", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V,
                              [](CommandContext& context) { paste_selected_values(context.editor, context.renderer); },
                              [](CommandContext& context) {
                                  return has_selection(context) && !context.editor.tools.copiedValues.empty();
                              }));
    add_command(registry, command("edit.escape", "Stop the tool, or clear the selection", "Edit", ImGuiKey_Escape,
                                  [](CommandContext& context) {
                                      if (context.editor.tools.tool != T_SELECT)
                                          context.editor.tools.tool = T_SELECT;
                                      else
                                          select_only(context.editor, {});
                                  }));
    add_command(registry, toggle("edit.sync_collision", "Move collision with its mesh", "Edit",
                                 [](CommandContext& context) -> bool& { return context.editor.syncCollision; }));
    if (kDeveloperFeatures)
        add_command(registry, command(
                                  "edit.meshes047", "Meshes from 0.47...", "Edit", 0,
                                  [](CommandContext& context) {
                                      show_window(context.ui.showImport, kMeshes047Title);
                                      find_047(context.editor);
                                  },
                                  map_open));
    add_command(registry,
                command(
                    "edit.import", "Import asset (model, texture, skybox, clouds, sound)...", "Edit", 0,
                    [](CommandContext& context) { show_window(context.ui.showImport2, kImportTitle); }, folder_open));
}

static void add_align_commands(CommandRegistry& registry) {
    static const char* const kAxisNames[3] = {"X", "Y", "Z"};
    static const char* const kSideIds[3] = {"min", "centre", "max"};
    static const char* const kSideNames[3] = {"low sides", "centres", "high sides"};
    for (int axis = 0; axis < 3; axis++)
        for (int side = 0; side < 3; side++) {
            std::string id = std::string("align.") + kAxisNames[axis] + "_" + kSideIds[side];
            std::string name = std::string("Align ") + kAxisNames[axis] + ": " + kSideNames[side];
            CommandSpec spec = command("", "", "Align", 0, [axis, side](CommandContext& context) {
                align_selection(context.editor, context.renderer, axis, (AlignSide)side);
            });
            spec.id = id;
            spec.name = name;
            spec.enabled = [](CommandContext& context) {
                return context.editor.selSet.size() >= 2;
            };
            add_command(registry, spec);
        }
    for (int axis = 0; axis < 3; axis++) {
        CommandSpec spec = command("", "", "Align", 0, [axis](CommandContext& context) {
            distribute_selection(context.editor, context.renderer, axis);
        });
        spec.id = std::string("align.distribute_") + kAxisNames[axis];
        spec.name = std::string("Distribute evenly along ") + kAxisNames[axis];
        spec.enabled = [](CommandContext& context) {
            return context.editor.selSet.size() >= 3;
        };
        add_command(registry, spec);
    }
}

static void add_view_commands(CommandRegistry& registry) {
    for (int list = 0; list < L_COUNT; list++) {
        CommandSpec spec = toggle("", kListName[list], "View",
                                  [list](CommandContext& context) -> bool& { return context.editor.listShown[list]; });
        spec.id = "view.list_" + std::to_string(list);
        add_command(registry, spec);
    }
    add_command(registry, toggle("view.shadows", "Shadows", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.shadows; }));
    add_command(registry, toggle("view.normals", "Normal maps", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.normals; }));
    add_command(registry, toggle("view.fog", "Fog", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.fog; }));
    CommandSpec foliage = toggle(
        "view.foliage", "Foliage (grass layer)", "View",
        [](CommandContext& context) -> bool& { return context.renderer.view.foliage; }, ImGuiKey_G);
    foliage.run = [](CommandContext& context) {
        context.renderer.view.foliage = !context.renderer.view.foliage;
        context.renderer.shadowDirty = true;
        context.editor.log.status = context.renderer.view.foliage ? "foliage shown" : "foliage hidden";
    };
    add_command(registry, foliage);
    add_command(registry, toggle("view.decals", "Projected decals", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.decals; }));
    add_command(registry, toggle("view.game_look", "Lit (game): the game's lighting, exposure and tone mapping", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.gameLook; }));
    add_command(registry, toggle("view.unlit", "Unlit (albedo)", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.view.unlit; }));
    if (kDeveloperFeatures)
        add_command(registry,
                    toggle("view.flip_blend", "Flip vertex blend", "View",
                           [](CommandContext& context) -> bool& { return context.renderer.view.flipBlend; }));
    CommandSpec lightCheck =
        toggle("view.light_check", "Lighting check (colour meshes by probe coverage)", "View",
               [](CommandContext& context) -> bool& { return context.renderer.view.lightCheck; });
    lightCheck.run = [](CommandContext& context) {
        bool& shown = context.renderer.view.lightCheck;
        shown = !shown;
        context.ui.checkNow = shown;  // switched on: the check runs, as from the Lighting panel
    };
    lightCheck.enabled = map_open;
    add_command(registry, lightCheck);
    add_command(registry, toggle("view.game_view", "Game view (in-game look)", "View",
                                 [](CommandContext& context) -> bool& { return context.renderer.gameView.shown; }));
    add_command(registry, toggle("view.browser", "Asset browser (models, particles, textures, sounds)", "View",
                                 [](CommandContext& context) -> bool& { return context.ui.browser.shown; }));
    add_command(registry, toggle("view.anomalies", "Anomalies (zones, effects, settings)", "View",
                                 [](CommandContext& context) -> bool& { return context.ui.showAnom; }));
    add_command(registry, toggle("view.sounds", "Sounds (emitters, environments, audition)", "View",
                                 [](CommandContext& context) -> bool& { return context.ui.showSounds; }));
    add_command(registry, toggle("view.ground", "Ground (sculpt, smooth, flatten, blend)", "View",
                                 [](CommandContext& context) -> bool& { return context.ui.showGround; }));
    add_command(registry,
                toggle("view.log", "Log", "View", [](CommandContext& context) -> bool& { return context.ui.showLog; }));
    add_command(registry, command("view.reset_layout", "Reset layout (dock the panels as at first start)", "View", 0,
                                  [](CommandContext& context) { context.ui.layoutPending = true; }));
    add_command(registry, command(
                              "view.content_drawer", "Content drawer (asset browser: open tall, or fold to its tab)",
                              "View", ImGuiMod_Ctrl | ImGuiKey_Space,
                              [](CommandContext& context) { context.ui.drawerPending = true; }, folder_open));
    DEV_DEFAULT(add_command(registry, toggle("view.demo", "ImGui demo", "View",
                                             [](CommandContext& context) -> bool& { return context.ui.showDemo; }));)
    DEV_DEFAULT(
        add_command(registry, toggle("view.style_editor", "ImGui style editor (try theme values)", "View",
                                     [](CommandContext& context) -> bool& { return context.ui.showStyleEditor; }));)
    add_command(registry,
                command(
                    "view.frame", "Frame the selection", "View", ImGuiKey_F,
                    [](CommandContext& context) { frame_selection(context.editor, context.renderer); }, has_selection));
    add_command(registry, command(
                              "view.preview_camera", "Place the game view's camera here", "View", ImGuiKey_P,
                              [](CommandContext& context) {
                                  gv_place_here(context.renderer);
                                  show_window(context.renderer.gameView.shown, kGameViewTitle);
                                  context.editor.log.status = "preview camera placed";
                              },
                              map_open));
}

static void add_scale_commands(CommandRegistry& registry) {
    for (float step : theme::kScaleSteps) {
        CommandSpec spec = command("", "", "Scale", 0, [step](CommandContext& context) {
            set_ui_scale(context.editor.settings, context.ui, step);
        });
        spec.id = "view.scale_" + std::to_string((int)lroundf(step * 100));
        spec.name = "Interface scale: " + theme::scale_name(step);
        spec.checked = [step](CommandContext& context) {
            return context.editor.settings.uiScale == step;
        };
        add_command(registry, spec);
    }
}

static void add_camera_commands(CommandRegistry& registry) {
    for (int slot = 1; slot <= kBookmarkSlots; slot++) {
        ImGuiKey digit = (ImGuiKey)(ImGuiKey_0 + slot);
        CommandSpec store = command("", "", "Camera", ImGuiMod_Ctrl | digit, [slot](CommandContext& context) {
            store_bookmark(context.editor, context.renderer.cam, slot);
        });
        store.id = "camera.store_" + std::to_string(slot);
        store.name = "Store camera bookmark " + std::to_string(slot);
        add_command(registry, store);
        CommandSpec recall = command("", "", "Camera", digit, [slot](CommandContext& context) {
            recall_bookmark(context.editor, context.renderer.cam, slot);
        });
        recall.id = "camera.recall_" + std::to_string(slot);
        recall.name = "Recall camera bookmark " + std::to_string(slot);
        add_command(registry, recall);
    }
}

// The 0.47 port tools: developer-only.
static void add_port_commands(CommandRegistry& registry) {
    auto hasReference = [](CommandContext& context) {
        const Settings& settings = context.editor.settings;
        return tools_full(settings) && settings.wsOpen >= 0 && !settings.workspaces[settings.wsOpen].reference.empty();
    };
    add_command(registry,
                command(
                    "tools.port", "Port map from 0.47...", "Tools", 0,
                    [](CommandContext& context) { show_window(context.ui.showPort, kPortTitle); }, hasReference));
    add_command(registry, command(
                              "tools.verify", "Verify converters (log)", "Tools", 0,
                              [](CommandContext& context) {
                                  show_window(context.ui.showLog, kLogTitle);
                                  run_cli(context.editor.settings, context.editor.log, context.editor.jobs,
                                          context.editor.tasks, "verify", "tool", "Verify converters", nullptr);
                              },
                              [hasReference](CommandContext& context) {
                                  return hasReference(context) && !context.editor.jobs.running;
                              }));
}

static void add_tool_commands(CommandRegistry& registry) {
    // Q, W and E fly the camera (as A, S, D), so the transform keys sit beside them: R rotates, T moves (translate),
    // Y scales; V selects, as in most design tools.
    add_command(registry, tool_command("tools.select", "Select tool", T_SELECT, -1, ImGuiKey_V));
    add_command(registry, tool_command("tools.place", "Place tool (the asset browser's model)", T_PLACE));
    add_command(registry, tool_command("tools.brush", "Scatter brush (the brush's models)", T_BRUSH));
    add_command(registry, tool_command("tools.move", "Move gizmo", T_SELECT, 0, ImGuiKey_T));
    add_command(registry, tool_command("tools.rotate", "Rotate gizmo", T_SELECT, 1, ImGuiKey_R));
    add_command(registry, tool_command("tools.scale", "Scale gizmo", T_SELECT, 2, ImGuiKey_Y));
    CommandSpec pivot = command("tools.pivot", "Pivot at the objects' origins (off: at the models' centre)", "Tools", 0,
                                [](CommandContext& context) {
                                    Settings& settings = context.editor.settings;
                                    settings.pivotAtOrigin = !settings.pivotAtOrigin;
                                    if (!settings.headless)
                                        save_settings(settings);
                                    context.editor.log.status = settings.pivotAtOrigin ? "pivot: the objects' origins"
                                                                                       : "pivot: the models' centre";
                                });
    pivot.checked = [](CommandContext& context) {
        return context.editor.settings.pivotAtOrigin;
    };
    add_command(registry, pivot);
    add_command(registry, command("tools.reload_theme", "Reload theme", "Tools", 0,
                                  [](CommandContext& context) { context.ui.reloadTheme = true; }));
    add_command(registry, command("tools.next_gizmo", "Next gizmo (move, rotate, scale)", "Tools", ImGuiKey_Space,
                                  [](CommandContext& context) {
                                      context.editor.tools.tool = T_SELECT;
                                      context.editor.tools.gizmo = (context.editor.tools.gizmo + 1) % 3;
                                  }));
    CommandSpec measure = command(
        "tools.measure", "Measure (distance, height, path)", "Tools", ImGuiKey_M,
        [](CommandContext& context) {
            EditTools& tools = context.editor.tools;
            tools.tool = tools.tool == T_MEASURE ? T_SELECT : T_MEASURE;
            tools.measure.points.clear();
        },
        map_open);
    measure.checked = [](CommandContext& context) {
        return context.editor.tools.tool == T_MEASURE;
    };
    add_command(registry, measure);
    add_command(registry, command(
                              "tools.place_decal", "Place decal at view centre", "Tools", 0,
                              [](CommandContext& context) {
                                  std::string material = decal_material_to_place(context.editor, context.ui.browser);
                                  if (material.empty())
                                      context.editor.log.status = "pick a decal material in the asset browser first";
                                  else
                                      place_decal_at_view_centre(context.editor, context.renderer, material);
                              },
                              map_open));
}

// The package's README.txt next to the exe, else the README on GitHub (a developer build).
static void open_getting_started(CommandContext& context) {
    const Settings& settings = context.editor.settings;
    std::error_code ec;
    fs::path readme = settings.exeDir / "README.txt";
    std::wstring target = fs::exists(readme, ec) ? readme.wstring() : kReadmeUrl;
    if (!settings.headless)
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    context.editor.log.status = "Getting started: " + narrow(target);
}

static void add_help_commands(CommandRegistry& registry) {
    add_command(registry, command("help.palette", "Command palette", "Help", ImGuiMod_Ctrl | ImGuiKey_K,
                                  [](CommandContext& context) { open_palette(context.ui); }));
    add_command(registry, toggle("help.keys", "Keyboard shortcuts...", "Help",
                                 [](CommandContext& context) -> bool& { return context.ui.keys.shown; }));
    add_command(registry, toggle("help.cheat_sheet", "Shortcut cheat sheet", "Help",
                                 [](CommandContext& context) -> bool& { return context.ui.keys.cheatSheet; }));
    add_command(registry, command("help.getting_started", "Getting started", "Help", 0, open_getting_started));
    add_command(registry, toggle("help.about", "About Vostok Editor", "Help",
                                 [](CommandContext& context) -> bool& { return context.ui.showAbout; }));
}

static const std::pair<const char*, const char*> kCommandIcons[] = {
    {"file.new", ICON_LC_FILE_PLUS},
    {"file.open", ICON_LC_FOLDER_OPEN},
    {"file.save", ICON_LC_SAVE},
    {"file.bake", ICON_LC_HAMMER},
    {"file.play", ICON_LC_PLAY},
    {"file.cancel_bake", ICON_LC_BAN},
    {"file.stop_play", ICON_LC_SQUARE},
    {"file.bake_window", ICON_LC_LIST_CHECKS},
    {"file.preferences", ICON_LC_SETTINGS},
    {"file.exit", ICON_LC_LOG_OUT},
    {"edit.undo", ICON_LC_UNDO_2},
    {"edit.redo", ICON_LC_REDO_2},
    {"edit.history", ICON_LC_HISTORY},
    {"edit.copy", ICON_LC_COPY},
    {"edit.paste", ICON_LC_CLIPBOARD_PASTE},
    {"edit.duplicate", ICON_LC_COPY_PLUS},
    {"edit.delete", ICON_LC_TRASH_2},
    {"edit.drop", ICON_LC_ARROW_DOWN_TO_LINE},
    {"edit.import", ICON_LC_IMPORT},
    {"view.browser", ICON_LC_LIBRARY},
    {"view.anomalies", ICON_LC_ATOM},
    {"view.sounds", ICON_LC_AUDIO_LINES},
    {"view.ground", ICON_LC_MOUNTAIN},
    {"view.game_view", ICON_LC_MONITOR},
    {"view.log", ICON_LC_SCROLL_TEXT},
    {"view.frame", ICON_LC_FOCUS},
    {"view.reset_layout", ICON_LC_LAYOUT_DASHBOARD},
    {"view.content_drawer", ICON_LC_PANEL_BOTTOM_OPEN},
    {"tools.select", ICON_LC_MOUSE_POINTER_2},
    {"tools.place", ICON_LC_SQUARE_PLUS},
    {"tools.brush", ICON_LC_BRUSH},
    {"tools.measure", ICON_LC_RULER},
    {"tools.move", ICON_LC_MOVE},
    {"tools.rotate", ICON_LC_ROTATE_CW},
    {"tools.scale", ICON_LC_SCALE_3D},
    {"tools.reload_theme", ICON_LC_PALETTE},
    {"help.palette", ICON_LC_COMMAND},
    {"help.keys", ICON_LC_KEYBOARD},
    {"help.getting_started", ICON_LC_BOOK_OPEN},
    {"help.about", ICON_LC_INFO},
};

// The reasons the palette shows for a command it cannot run, where the usual ones would not say it.
static const std::pair<const char*, const char*> kDisabledReasons[] = {
    {"edit.undo", "nothing to undo"},
    {"edit.redo", "nothing to redo"},
    {"edit.paste", "copy objects first"},
    {"edit.paste_values", "select objects and copy values first"},
    {"file.cancel_bake", "no bake is running"},
    {"file.stop_play", "no play test is running"},
    {"align.distribute_X", "select three or more objects"},
    {"align.distribute_Y", "select three or more objects"},
    {"align.distribute_Z", "select three or more objects"},
};

// Once, before the first frame, in menu order.

void register_editor_commands(CommandRegistry& registry) {
    add_file_commands(registry);
    add_edit_commands(registry);
    add_align_commands(registry);
    add_view_commands(registry);
    add_scale_commands(registry);
    add_camera_commands(registry);
    if (kDeveloperFeatures)
        add_port_commands(registry);
    add_tool_commands(registry);
    add_help_commands(registry);
    for (auto [id, icon] : kCommandIcons) {
        int index = find_command(registry, id);
        if (index >= 0)
            registry.commands[index].icon = icon;
    }
    for (CommandSpec& spec : registry.commands)
        if (spec.group == "Align")
            spec.whyDisabled = "select two or more objects";
    for (auto [id, reason] : kDisabledReasons) {
        int index = find_command(registry, id);
        if (index >= 0)
            registry.commands[index].whyDisabled = reason;
    }
}
