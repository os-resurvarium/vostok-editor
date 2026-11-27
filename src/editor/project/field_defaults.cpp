#include "project/field_defaults.h"
#include "app/commands.h"
#include "core/nodes.h"
#include "project/value_clipboard.h"

// Empty for meshes and collision objects: the game's format gives them no id.
std::string object_id(const bc::Node& object) {
    std::string guid = gets(&object, "guid_path");
    if (!guid.empty())
        return "guid " + guid;
    std::string name = gets(&object, "full_name");
    return name.empty() ? "" : "name " + name;
}
// An id two objects share is left out: it names neither.
void index_shipped(ShippedMap& shipped) {
    shipped.byId.clear();
    std::set<std::string> shared;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(shipped.map, list))
            for (int index = 0; index < (int)objects->kids.size(); index++) {
                std::string id = object_id(objects->kids[index]);
                if (!id.empty() && !shipped.byId.emplace(id, Sel{list, index}).second)
                    shared.insert(id);
            }
    for (const std::string& id : shared)
        shipped.byId.erase(id);
}
// From the archives only, without the overlay's edits.
void load_shipped_map(ShippedMap& shipped, const Vfs& vfs, const std::string& map) {
    if (shipped.name == map)
        return;
    shipped = ShippedMap{};
    shipped.name = map;
    std::vector<uint8_t> bytes;
    if (!vfs.read("projects/" + map + "/client_project", bytes, false))
        return;
    try {
        shipped.map.root = bc::load(bytes);
        shipped.map.loaded = true;
        shipped.found = true;
        index_shipped(shipped);
    } catch (...) {
        shipped.found = false;
    }
}
// shortcut: an object without an id is matched by its place, so after a mesh is deleted or added before it, a mesh of
// the same model further on may answer; give meshes an editor-only id when this misleads.
const bc::Node* shipped_object(const ShippedMap& shipped, const Project& project, const Sel& object) {
    const bc::Node* current = obj(project, object.list, object.index);
    if (!current || !shipped.found)
        return nullptr;
    std::string id = object_id(*current);
    if (!id.empty()) {
        auto found = shipped.byId.find(id);
        return found == shipped.byId.end() ? nullptr : obj(shipped.map, found->second.list, found->second.index);
    }
    const bc::Node* samePlace = obj(shipped.map, object.list, object.index);
    std::string model = gets(current, "model_name");
    return samePlace && !model.empty() && object_id(*samePlace).empty() && gets(samePlace, "model_name") == model
               ? samePlace
               : nullptr;
}
// Path steps are field names in tables, indices in arrays.
template <class NodeType> static NodeType* node_at(NodeType* node, const std::vector<std::string>& path) {
    for (const std::string& step : path) {
        if (!node)
            return nullptr;
        if (node->kind() == bc::ARRAY) {
            size_t index = (size_t)atoi(step.c_str());
            node = index < node->kids.size() ? &node->kids[index] : nullptr;
        } else
            node = node->child(step);
    }
    return node;
}
const bc::Node* shipped_field(const ShippedMap& shipped, const Project& project, const Sel& object,
                              const std::vector<std::string>& path) {
    return node_at(shipped_object(shipped, project, object), path);
}
int reset_to_shipped(Project& project, const ShippedMap& shipped, const std::vector<Sel>& objects,
                     const std::vector<std::string>& path) {
    std::vector<std::pair<bc::Node*, const bc::Node*>> resets;
    for (const Sel& object : objects) {
        bc::Node* field = node_at(obj(project, object.list, object.index), path);
        const bc::Node* value = shipped_field(shipped, project, object, path);
        if (field && value && same_kind(*field, *value))
            resets.push_back({field, value});
    }
    if (resets.empty() || path.empty())
        return 0;
    begin_command(project, "Reset " + path.back());
    for (auto& [field, value] : resets)
        assign_value(*field, *value);
    return (int)resets.size();
}
