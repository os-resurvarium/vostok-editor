#include "project/editor_data.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/project.h"

const char* const kHiddenField = "editor_hidden";
const char* const kFrozenField = "editor_frozen";
const char* const kGroupField = "editor_group";
const char* const kLayerField = "editor_layer";
const char* const kSetsField = "editor_sets";
const char* const kPrefabField = "editor_prefab";
const char* const kPrefabInstanceField = "editor_prefab_instance";
const char* const kPrefabKeyField = "editor_prefab_key";
const char* const kPrefabRevisionField = "editor_prefab_revision";

bool is_editor_field(const std::string& name) {
    return name.rfind("editor_", 0) == 0;
}
bool read_editor_flag(const bc::Node* object, const char* field) {
    const bc::Node* node = object ? object->child(field) : nullptr;
    return node && node->kind() == bc::BOOL && node->val != 0;
}
std::string read_editor_text(const bc::Node* object, const char* field) {
    const bc::Node* node = object ? object->child(field) : nullptr;
    return node && node->kind() == bc::STRING ? node->text() : "";
}
int read_editor_number(const bc::Node* object, const char* field) {
    const bc::Node* node = object ? object->child(field) : nullptr;
    return node && node->kind() == bc::INT ? node->as_int() : 0;
}
static void remove_field(bc::Node& object, const char* field) {
    object.kids.erase(std::remove_if(object.kids.begin(), object.kids.end(),
                                     [field](const bc::Node& kid) { return kid.name == field; }),
                      object.kids.end());
}
static bc::Node& field_of(bc::Node& object, const char* field) {
    if (bc::Node* existing = object.child(field))
        return *existing;
    bc::Node added;
    added.name = field;
    added.hash = bc::name_hash(field);
    object.kids.push_back(added);
    return object.kids.back();
}
// Off removes the field, so an object without editor data keeps its original bytes.
void write_editor_flag(bc::Node& object, const char* field, bool on) {
    if (!on) {
        remove_field(object, field);
        return;
    }
    bc::Node& node = field_of(object, field);
    node.type = bc::BOOL;
    node.data.clear();
    node.val = 1;
}
void write_editor_text(bc::Node& object, const char* field, const std::string& text) {
    if (text.empty()) {
        remove_field(object, field);
        return;
    }
    bc::Node& node = field_of(object, field);
    node.type = bc::STRING;
    node.set_text(text);
}
void write_editor_number(bc::Node& object, const char* field, int number) {
    if (number == 0) {
        remove_field(object, field);
        return;
    }
    bc::Node& node = field_of(object, field);
    node.type = bc::INT;
    node.data.clear();
    node.val = (uint32_t)number;
    node.count = 4;
}
// keepLayer: a duplicate or pasted copy keeps its layer but joins no group or set.
void strip_editor_fields(bc::Node& copy, bool keepLayer) {
    copy.kids.erase(std::remove_if(copy.kids.begin(), copy.kids.end(),
                                   [keepLayer](const bc::Node& kid) {
                                       return is_editor_field(kid.name) && !(keepLayer && kid.name == kLayerField);
                                   }),
                    copy.kids.end());
}
void read_editor_fields(const Project& project, Inst& inst) {
    const bc::Node* object = obj(project, inst.list, inst.index);
    inst.hidden = read_editor_flag(object, kHiddenField);
    inst.frozen = read_editor_flag(object, kFrozenField);
    inst.group = read_editor_text(object, kGroupField);
    inst.layer = read_editor_text(object, kLayerField);
}
// Cheaper than a rebuild after an edit of editor fields only.
void refresh_editor_fields(Project& project) {
    for (Inst& inst : project.inst)
        read_editor_fields(project, inst);
    project.instRevision++;
}

std::vector<std::string> split_names(const std::string& lines) {
    std::vector<std::string> names;
    std::istringstream in(lines);
    for (std::string name; std::getline(in, name);)
        if (!name.empty())
            names.push_back(name);
    return names;
}
bool has_name(const std::string& lines, const std::string& name) {
    std::vector<std::string> names = split_names(lines);
    return std::find(names.begin(), names.end(), name) != names.end();
}
// Sorted, so the same sets give the same text.
std::string with_name(const std::string& lines, const std::string& name, bool member) {
    std::vector<std::string> names = split_names(lines);
    names.erase(std::remove(names.begin(), names.end(), name), names.end());
    if (member)
        names.push_back(name);
    std::sort(names.begin(), names.end());
    std::string text;
    for (const std::string& kept : names)
        text += (text.empty() ? "" : "\n") + kept;
    return text;
}

bool edit_objects(Editor& editor, const std::string& commandName, const std::vector<Sel>& objects,
                  const std::function<void(bc::Node&)>& change) {
    std::vector<bc::Node*> nodes;
    for (const Sel& object : objects)
        if (bc::Node* node = obj(editor.project, object.list, object.index))
            nodes.push_back(node);
    if (nodes.empty())
        return false;
    begin_command(editor.project, commandName);
    for (bc::Node* node : nodes)
        change(*node);
    refresh_editor_fields(editor.project);
    return true;
}
