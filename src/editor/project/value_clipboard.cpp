#include "project/value_clipboard.h"
#include "app/commands.h"
#include "app/editor.h"
#include "project/editor_data.h"
#include "project/multi_edit.h"
#include "project/project.h"
#include "tools/edit_tools.h"

bool is_object_identity(const std::string& field) {
    if (field == "guid_path" || is_editor_field(field))
        return true;
    for (const char* transform : kTransformFieldName)
        if (field == transform)
            return true;
    return false;
}
std::vector<CopiedValue> copy_values(const bc::Node& object) {
    std::vector<CopiedValue> values;
    for (const bc::Node& field : object.kids)
        if (!is_object_identity(field.name))
            values.push_back({field.name, field});
    return values;
}
bool same_kind(const bc::Node& first, const bc::Node& second) {
    if (first.kind() != second.kind())
        return false;
    return !first.vec() || first.float_count() == second.float_count();
}
// The target's own name stays.
void assign_value(bc::Node& target, const bc::Node& source) {
    target.val = source.val;
    target.type = source.type;
    target.extra = source.extra;
    target.count = source.count;
    target.data = source.data;
    target.kids = source.kids;
}
int paste_values(const std::vector<CopiedValue>& values, const std::vector<bc::Node*>& objects) {
    int set = 0;
    for (bc::Node* object : objects)
        for (const CopiedValue& copied : values)
            if (bc::Node* field = object->child(copied.name))
                if (same_kind(*field, copied.value)) {
                    assign_value(*field, copied.value);
                    set++;
                }
    return set;
}

static bool pastable(const std::vector<CopiedValue>& values, const std::vector<bc::Node*>& objects) {
    for (bc::Node* object : objects)
        for (const CopiedValue& copied : values)
            if (const bc::Node* field = object->child(copied.name))
                if (same_kind(*field, copied.value))
                    return true;
    return false;
}

void copy_selected_values(Editor& editor) {
    const bc::Node* object = obj(editor.project, editor.sel.list, editor.sel.index);
    if (!object)
        return;
    editor.tools.copiedValues = copy_values(*object);
    editor.log.status = "copied " + std::to_string(editor.tools.copiedValues.size()) + " values";
}
int paste_selected_values(Editor& editor, Renderer& renderer) {
    std::vector<bc::Node*> objects;
    for (const Sel& selected : sel_list(editor))
        if (bc::Node* object = obj(editor.project, selected.list, selected.index))
            objects.push_back(object);
    if (!pastable(editor.tools.copiedValues, objects)) {
        editor.log.status = "no selected object has a copied field";
        return 0;
    }
    begin_command(editor.project, "Paste values");
    int set = paste_values(editor.tools.copiedValues, objects);
    rebuild(editor, renderer);
    editor.log.status = "pasted " + std::to_string(set) + " values on " + std::to_string(objects.size()) + " objects";
    return set;
}
