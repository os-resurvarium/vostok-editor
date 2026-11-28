#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include <imgui_internal.h>  // MenuItemEx: a menu item with an icon column

static void menu_item(CommandContext& context, const char* id) {
    const CommandRegistry& registry = context.ui.commands;
    int index = find_command(registry, id);
    if (index < 0)
        return;  // a developer command the release build leaves out
    std::string key = chord_text(registry.keys[index]);
    const CommandSpec& spec = registry.commands[index];
    if (ImGui::MenuItemEx(spec.name.c_str(), spec.icon, key.empty() ? nullptr : key.c_str(),
                          command_checked(registry, index, context), command_enabled(registry, index, context)))
        run_command(registry, index, context);
}
static void menu_items(CommandContext& context, std::initializer_list<const char*> ids) {
    for (const char* id : ids)
        menu_item(context, id);
}
// In the order declared.
static void group_items(CommandContext& context, const std::string& group) {
    for (const CommandSpec& spec : context.ui.commands.commands)
        if (spec.group == group)
            menu_item(context, spec.id.c_str());
}

static void menu_recent(Editor& editor, Renderer& renderer, UiState& ui) {
    std::string prefix =
        editor.settings.wsOpen >= 0 ? editor.settings.workspaces[editor.settings.wsOpen].name + "|" : "";
    std::vector<std::string> maps;
    for (const std::string& entry : editor.settings.recentProjects)
        if (!prefix.empty() && entry.rfind(prefix, 0) == 0)
            maps.push_back(entry.substr(prefix.size()));
    if (!ImGui::BeginMenu("Open recent", !maps.empty()))
        return;
    for (const std::string& map : maps)
        if (ImGui::MenuItem(map.c_str()))
            request_open_map(editor, renderer, ui, map);
    ImGui::EndMenu();
}
static void menu_file(CommandContext& context) {
    if (!ImGui::BeginMenu("File"))
        return;
    menu_items(context, {"file.game_folders", "file.new", "file.open"});
    menu_recent(context.editor, context.renderer, context.ui);
    menu_items(context, {"file.recover", "file.save"});
    ImGui::Separator();
    menu_items(context, {"file.bake", "file.play", "file.cancel_bake", "file.stop_play", "file.bake_window"});
    ImGui::Separator();
    menu_items(context, {"file.preferences", "file.exit"});
    ImGui::EndMenu();
}
static void menu_edit(CommandContext& context) {
    if (!ImGui::BeginMenu("Edit"))
        return;
    menu_items(context, {"edit.undo", "edit.redo", "edit.history"});
    ImGui::Separator();
    menu_items(context, {"edit.copy", "edit.paste", "edit.duplicate", "edit.delete", "edit.drop", "edit.copy_values",
                         "edit.paste_values"});
    if (ImGui::BeginMenu("Align and distribute", context.editor.selSet.size() >= 2)) {
        group_items(context, "Align");
        ImGui::EndMenu();
    }
    prefab_selection_menu(context.editor, context.renderer, context.ui);
    ImGui::Separator();
    menu_items(context, {"edit.sync_collision", "edit.meshes047", "edit.import"});
    ImGui::EndMenu();
}
// Each command has one place: the View menu shows and switches, Tools holds the editing tools.
static void menu_view(CommandContext& context) {
    if (!ImGui::BeginMenu("View"))
        return;
    if (ImGui::BeginMenu("Show")) {
        for (int list = 0; list < L_COUNT; list++)
            menu_item(context, ("view.list_" + std::to_string(list)).c_str());
        ImGui::EndMenu();
    }
    ImGui::Separator();
    menu_items(context, {"view.shadows", "view.normals", "view.fog", "view.foliage", "view.decals", "view.game_look",
                         "view.unlit", "view.flip_blend", "view.game_view", "view.preview_camera"});
    ImGui::Separator();
    menu_items(context, {"view.browser", "view.content_drawer", "view.anomalies", "view.sounds", "view.ground",
                         "view.log", "view.demo", "view.style_editor"});
    ImGui::Separator();
    menu_items(context, {"view.frame", "view.reset_layout"});
    if (ImGui::BeginMenu("Interface scale")) {
        group_items(context, "Scale");
        ImGui::EndMenu();
    }
    ImGui::EndMenu();
}
static void menu_tools(CommandContext& context) {
    if (!ImGui::BeginMenu("Tools"))
        return;
    const Settings& settings = context.editor.settings;
    if (tools_full(settings)) {
        menu_items(context, {"tools.port", "tools.verify"});
        if (settings.wsOpen < 0 || settings.workspaces[settings.wsOpen].reference.empty())
            ImGui::TextDisabled("Port map needs a 0.47 folder (optional, File > Game folders)");
        ImGui::Separator();
    }
    menu_items(context, {"tools.select", "tools.place", "tools.brush", "tools.measure"});
    ImGui::Separator();
    menu_items(context, {"tools.move", "tools.rotate", "tools.scale", "tools.next_gizmo", "tools.pivot"});
    ImGui::Separator();
    menu_item(context, "tools.reload_theme");
    ImGui::EndMenu();
}
static void menu_help(CommandContext& context) {
    if (!ImGui::BeginMenu("Help"))
        return;
    group_items(context, "Help");
    ImGui::EndMenu();
}

static void menu_status(Editor& editor) {
    ImGui::TextDisabled("|  %s%s  |  %s", editor.project.loaded ? editor.project.name.c_str() : "no map",
                        editor.project.dirty ? " *" : "", editor.log.status.c_str());
}

void ui_menu_bar(Editor& editor, Renderer& renderer, UiState& ui) {
    if (ImGui::BeginMainMenuBar()) {
        CommandContext context{editor, renderer, ui};
        theme::push_menu_style();
        menu_file(context);
        menu_edit(context);
        menu_view(context);
        menu_tools(context);
        menu_help(context);
        theme::pop_menu_style();
        menu_status(editor);
        ImGui::EndMainMenuBar();
    }
}
