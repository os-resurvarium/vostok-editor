#include "project/editor_layers.h"
#include "app/editor.h"
#include "project/editor_data.h"
#include "project/project.h"

std::vector<std::string> layer_names(const Project& project) {
    std::set<std::string> names;
    for (const Inst& inst : project.inst)
        if (!inst.layer.empty())
            names.insert(inst.layer);
    return {names.begin(), names.end()};
}
std::vector<Sel> layer_members(const Project& project, const std::string& layer) {
    std::vector<Sel> members;
    for (const Inst& inst : project.inst)
        if (!layer.empty() && inst.layer == layer)
            members.push_back({inst.list, inst.index});
    return members;
}
void move_to_layer(Editor& editor, const std::vector<Sel>& objects, const std::string& layer) {
    auto change = [&layer](bc::Node& object) {
        write_editor_text(object, kLayerField, layer);
    };
    if (edit_objects(editor, "Move to layer", objects, change))
        editor.log.status = std::to_string(objects.size()) + " objects moved to " +
                            (layer.empty() ? std::string("no layer") : "layer \"" + layer + "\"");
}
void rename_layer(Editor& editor, const std::string& from, const std::string& to) {
    if (to.empty() || to == from)
        return;
    auto change = [&to](bc::Node& object) {
        write_editor_text(object, kLayerField, to);
    };
    edit_objects(editor, "Rename layer", layer_members(editor.project, from), change);
}

// Read from the objects: sets are not kept in the instances.
std::vector<std::string> set_names(const Project& project) {
    std::set<std::string> names;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (const bc::Node& object : objects->kids)
                for (const std::string& name : split_names(read_editor_text(&object, kSetsField)))
                    names.insert(name);
    return {names.begin(), names.end()};
}
std::vector<Sel> set_members(const Project& project, const std::string& set) {
    std::vector<Sel> members;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (int index = 0; index < (int)objects->kids.size(); index++)
                if (has_name(read_editor_text(&objects->kids[index], kSetsField), set))
                    members.push_back({list, index});
    return members;
}
static bool change_set(Editor& editor, const std::string& commandName, const std::vector<Sel>& objects,
                       const std::string& set, bool member) {
    auto change = [&set, member](bc::Node& object) {
        write_editor_text(object, kSetsField, with_name(read_editor_text(&object, kSetsField), set, member));
    };
    return !set.empty() && edit_objects(editor, commandName, objects, change);
}
void add_to_set(Editor& editor, const std::vector<Sel>& objects, const std::string& set) {
    change_set(editor, "Add to set", objects, set, true);
}
void remove_from_set(Editor& editor, const std::vector<Sel>& objects, const std::string& set) {
    change_set(editor, "Remove from set", objects, set, false);
}
void delete_set(Editor& editor, const std::string& set) {
    if (change_set(editor, "Delete set", set_members(editor.project, set), set, false))
        editor.log.status = "set \"" + set + "\" deleted";
}
