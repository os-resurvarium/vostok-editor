#include "project/editor_groups.h"
#include "app/editor.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "tools/edit_tools.h"

// The given objects first, in order, then the rest of their groups; the open group's members select alone.
std::vector<Sel> with_groups(const Project& project, const std::string& openGroup, const std::vector<Sel>& objects) {
    std::vector<Sel> result;
    std::set<long long> seen;
    std::set<std::string> groups;
    for (const Sel& object : objects) {
        if (!seen.insert(sel_key(object.list, object.index)).second)
            continue;
        result.push_back(object);
        std::string group = read_editor_text(obj(project, object.list, object.index), kGroupField);
        if (!group.empty() && group != openGroup)
            groups.insert(group);
    }
    if (groups.empty())
        return result;
    for (const Inst& inst : project.inst)
        if (!inst.group.empty() && groups.count(inst.group) && seen.insert(sel_key(inst.list, inst.index)).second)
            result.push_back({inst.list, inst.index});
    return result;
}
std::vector<Sel> group_members(const Project& project, const std::string& group) {
    std::vector<Sel> members;
    for (const Inst& inst : project.inst)
        if (!group.empty() && inst.group == group)
            members.push_back({inst.list, inst.index});
    return members;
}
std::vector<std::string> group_names(const Project& project) {
    std::set<std::string> names;
    for (const Inst& inst : project.inst)
        if (!inst.group.empty())
            names.insert(inst.group);
    return {names.begin(), names.end()};
}
std::string free_group_name(const Project& project, const std::string& base) {
    std::vector<std::string> taken = group_names(project);
    std::string name = base;
    for (int number = 2; std::binary_search(taken.begin(), taken.end(), name); number++)
        name = base + " " + std::to_string(number);
    return name;
}

void select_clicked(Editor& editor, const Sel& clicked, bool toggle) {
    if (!clicked.valid()) {
        if (!toggle)
            select_only(editor, {});
        return;
    }
    std::vector<Sel> picked = with_groups(editor.project, editor.openGroup, {clicked});
    std::rotate(picked.begin(), picked.begin() + 1, picked.end());  // the clicked object last: the primary one
    if (!toggle) {
        select_set(editor, picked);
        return;
    }
    bool remove = is_selected(editor, clicked.list, clicked.index);
    std::set<long long> pickedKeys;
    for (const Sel& object : picked)
        pickedKeys.insert(sel_key(object.list, object.index));
    std::vector<Sel> selection;
    for (const Sel& selected : editor.selSet)
        if (!pickedKeys.count(sel_key(selected.list, selected.index)))
            selection.push_back(selected);
    if (!remove)
        selection.insert(selection.end(), picked.begin(), picked.end());
    select_set(editor, selection);
}

std::string make_group(Editor& editor, const std::vector<Sel>& objects, const std::string& name) {
    std::string group = name.empty() ? free_group_name(editor.project, "group") : name;
    auto change = [&group](bc::Node& object) {
        write_editor_text(object, kGroupField, group);
    };
    if (!edit_objects(editor, "Group", objects, change))
        return "";
    editor.log.status =
        "group \"" + group + "\": " + std::to_string(group_members(editor.project, group).size()) + " objects";
    return group;
}
void ungroup(Editor& editor, const std::vector<Sel>& objects) {
    std::vector<Sel> members;
    for (const Sel& object : objects) {
        std::string group = read_editor_text(obj(editor.project, object.list, object.index), kGroupField);
        if (group.empty())
            continue;
        std::vector<Sel> groupMembers = group_members(editor.project, group);
        members.insert(members.end(), groupMembers.begin(), groupMembers.end());
        if (group == editor.openGroup)
            editor.openGroup.clear();
    }
    edit_objects(editor, "Ungroup", members, [](bc::Node& object) { write_editor_text(object, kGroupField, ""); });
}
void rename_group(Editor& editor, const std::string& from, const std::string& to) {
    if (to.empty() || to == from)
        return;
    auto change = [&to](bc::Node& object) {
        write_editor_text(object, kGroupField, to);
    };
    if (edit_objects(editor, "Rename group", group_members(editor.project, from), change) && editor.openGroup == from)
        editor.openGroup = to;
}

void enter_group(Editor& editor, const std::string& group) {
    editor.openGroup = group;
    bool inside = editor.sel.valid() &&
                  read_editor_text(obj(editor.project, editor.sel.list, editor.sel.index), kGroupField) == group;
    select_only(editor, inside ? editor.sel : Sel{});
    editor.log.status = "inside group \"" + group + "\"";
}
void leave_group(Editor& editor) {
    if (editor.openGroup.empty())
        return;
    editor.openGroup.clear();
    std::vector<Sel> selection = with_groups(editor.project, "", sel_list(editor));
    if (!selection.empty())
        std::rotate(selection.begin(), selection.begin() + 1, selection.end());  // the primary stays primary
    select_set(editor, selection);
    editor.log.status = "left the group";
}
