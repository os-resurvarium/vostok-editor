#include "ui/ui.h"
#include "ui/panel_titles.h"
#include "app/command_registry.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/edits.h"
#include "project/editor_data.h"
#include "project/field_defaults.h"
#include "project/multi_edit.h"
#include "project/project.h"
#include "project/value_clipboard.h"
#include "project/selection.h"
#include "render/models.h"
#include "tools/edit_tools.h"

static void inspector_heading(Editor& editor, size_t count) {
    Inst* instance = inst_of(editor.project, editor.sel.list, editor.sel.index);
    if (count > 1) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::ACCENT));
        ImGui::TextWrapped("%d selected: a field shows \xE2\x80\x94 where they differ; a change sets it on all",
                           (int)count);
        ImGui::PopStyleColor();
    }
    ImGui::Text("%s #%d  %s", kListName[editor.sel.list], editor.sel.index, instance ? instance->type.c_str() : "");
    if (instance && instance->list == L_VISUAL && instance->model) {
        ImGui::TextDisabled("%d surfaces, %d triangles%s%s", (int)instance->model->surfaces.size(),
                            (int)instance->model->indices.size() / 3, instance->model->collision ? ", collision" : "",
                            instance->model->surfaces.empty() ? "  (no static mesh)" : "");
        auto pairs = paired_collision(editor, editor.sel.index);
        ImGui::TextDisabled("%d collision objects move with it", (int)pairs.size());
    }
}
static std::string value_text(const bc::Node& field) {
    char text[96];
    switch (field.kind()) {
        case bc::BOOL:
            return field.val ? "on" : "off";
        case bc::INT:
            return std::to_string(field.as_int());
        case bc::FLOAT:
            snprintf(text, sizeof text, "%.4g", field.as_float());
            return text;
        case bc::STRING:
            return "\"" + field.text().substr(0, 40) + "\"";
        case bc::F2:
        case bc::F3:
        case bc::F4: {
            std::string vector;
            for (int component = 0; component < field.float_count(); component++) {
                snprintf(text, sizeof text, "%s%.3g", component ? ", " : "", field.floats()[component]);
                vector += text;
            }
            return vector;
        }
        default:
            return std::to_string(field.kids.size()) + " fields";
    }
}
// Reset puts back the shipped map's value (objects placed in the editor have none). True when it changed the map
// (one command).
static bool field_menu(Editor& editor, InspectorUi& inspector, const std::vector<Sel>& selection,
                       const std::vector<bc::Node*>& peers, const std::vector<std::string>& path,
                       const std::string& label) {
    std::vector<CopiedValue>& copied = editor.tools.copiedValues;
    if (ImGui::MenuItem("Copy value")) {
        copied = {{label, *peers[0]}};
        editor.log.status = "copied " + label;
    }
    bool pastable = copied.size() == 1 && same_kind(copied[0].value, *peers[0]);
    if (ImGui::MenuItem(("Paste value" + (pastable ? " (" + value_text(copied[0].value) + ")" : "")).c_str(), nullptr,
                        false, pastable)) {
        begin_command(editor.project, "Paste " + label);
        for (bc::Node* peer : peers)
            assign_value(*peer, copied[0].value);
        return true;
    }
    load_shipped_map(inspector.shipped, editor.vfs, editor.project.name);
    const bc::Node* shipped = shipped_field(inspector.shipped, editor.project, selection[0], path);
    std::string reset = "Reset to shipped value" + (shipped ? " (" + value_text(*shipped) + ")" : "");
    if (ImGui::MenuItem(reset.c_str(), nullptr, false, shipped != nullptr))
        return reset_to_shipped(editor.project, inspector.shipped, selection, path) > 0;
    if (!shipped)
        ImGui::TextDisabled(inspector.shipped.found ? "(the object or field is not in the shipped map)"
                                                    : "(the game ships no such map)");
    return false;
}
// The editor-only fields are left out: the Outliner edits them.
static void inspector_properties(Editor& editor, Renderer& renderer, UiState& ui, const std::vector<Sel>& selection) {
    std::vector<bc::Node*> objects;
    for (const Sel& selected : selection)
        if (bc::Node* object = obj(editor.project, selected.list, selected.index))
            objects.push_back(object);
    theme::section_header("Properties");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##field search", "search fields", &ui.inspector.search);
    FieldOptions options;
    options.filter = lower_text(ui.inspector.search);
    options.menu = [&](const std::vector<bc::Node*>& peers, const std::vector<std::string>& path,
                       const std::string& label) {
        return field_menu(editor, ui.inspector, selection, peers, path, label);
    };
    bool changed = false;
    for (PeerField& field : child_peers(objects))
        if (!is_editor_field(field.name))
            changed |= edit_nodes(editor.project, field.peers, field.name, objects.size(), &options);
    if (!changed)
        return;
    editor.project.dirty = true;
    bool probe = false;
    for (const Sel& selected : selection) {
        refresh(editor.project, editor.vfs, renderer, selected.list, selected.index);
        probe |= gets(obj(editor.project, selected.list, selected.index), "game_object_type") == "environment_probe";
    }
    if (probe)
        rebuild(editor, renderer);
}
static void command_buttons(CommandContext& context, std::initializer_list<const char*> ids) {
    const CommandRegistry& registry = context.ui.commands;
    bool first = true;
    for (const char* id : ids) {
        int command = find_command(registry, id);
        if (!first)
            ImGui::SameLine();
        first = false;
        ImGui::BeginDisabled(!command_enabled(registry, command, context));
        bool danger = strcmp(id, "edit.delete") == 0;  // Delete warns with its hover colour
        if (danger) {
            ImVec4 fill = theme::vec(theme::ERROR_FILL);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{fill.x, fill.y, fill.z, 0.45f});
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{fill.x, fill.y, fill.z, 0.7f});
        }
        if (ImGui::Button(registry.commands[command].name.c_str()))
            run_command(registry, command, context);
        if (danger)
            ImGui::PopStyleColor(2);
        ImGui::SetItemTooltip("%s", chord_text(registry.keys[command]).c_str());
        ImGui::EndDisabled();
    }
}
static void inspector_buttons(Editor& editor, Renderer& renderer, UiState& ui) {
    CommandContext context{editor, renderer, ui};
    command_buttons(context, {"edit.duplicate", "edit.delete", "edit.drop"});
    command_buttons(context, {"edit.copy_values", "edit.paste_values"});
    const bc::Node* object = obj(editor.project, editor.sel.list, editor.sel.index);
    std::string model = object_model(object);
    if (!model.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Find in browser"))
            browser_find(ui.browser, A_MODEL, model);
    }
    if (gets(object, "game_object_type") == "decal") {
        if (ImGui::Button("Pick decal material..."))
            pick_decal_material(ui.browser, gets(object, "decal_material"));
        ImGui::SetItemTooltip("the asset browser's decal materials: pick one, then Set on selected decals");
    }
}

void ui_inspector(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float displayHeight, float top) {
    ImGui::SetNextWindowPos({displayWidth - 420, top}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(420), (displayHeight - top) * 0.62f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kInspectorTitle)) {
        ImGui::PushItemWidth(theme::value_width(ImGui::GetContentRegionAvail().x));
        std::vector<Sel> selection = sel_list(editor);
        if (selection.empty() || !obj(editor.project, editor.sel.list, editor.sel.index))
            ImGui::TextDisabled("Click an object in the view or the Outliner.");
        else {
            inspector_heading(editor, selection.size());
            ui_transform(editor, renderer);
            inspector_buttons(editor, renderer, ui);
            selection = sel_list(editor);  // the buttons may have changed it
            if (!selection.empty() && obj(editor.project, editor.sel.list, editor.sel.index))
                inspector_properties(editor, renderer, ui, selection);
        }
        ImGui::PopItemWidth();
    }
    ImGui::End();
}
