#include "project/effects.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/edits.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

// Field order as the shipped maps have it.
static bc::Node new_particle_object() {
    bc::Node object;
    object.type = bc::TABLE;
    object.kids = {new_text_field("game_object_type", "particle"),
                   new_text_field("full_name", ""),
                   new_vector_field("pivot", 0, 0, 0),
                   new_vector_field("rotation", 0, 0, 0),
                   new_vector_field("scale", 1, 1, 1),
                   new_text_field("tool_name", "particle"),
                   new_bool_field("is_enabled", true),
                   new_text_field("name", ""),
                   new_text_field("lib_name", "base:particle"),
                   new_bool_field("is_scripted", false),
                   new_vector_field("position", 0, 0, 0),
                   new_text_field("particle_name", ""),
                   new_text_field("guid_path", kNewGuidPath)};
    return object;
}
// A new particle copies the map's first one, so it keeps the map's field set.
static const bc::Node* particle_template(Project& project) {
    if (const bc::Node* clients = list_node(project, L_CLIENT))
        for (const bc::Node& object : clients->kids)
            if (gets(&object, "game_object_type") == "particle")
                return &object;
    return nullptr;
}

int place_effect(Editor& editor, Renderer& renderer, const std::string& name, const float position[3],
                 const std::string& commandName) {
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (!clients)
        return -1;
    const bc::Node* found = particle_template(editor.project);
    bc::Node object = found ? *found : new_particle_object();
    begin_command(editor.project, commandName);
    fresh_guid(object);
    strip_editor_fields(object);
    std::string shortName = name.substr(name.rfind('/') + 1);
    const float zero[3] = {0, 0, 0}, one[3] = {1, 1, 1};
    if (bc::Node* field = object.child("particle_name"))
        field->set_text(name);
    if (bc::Node* field = object.child("name"))
        field->set_text(shortName);
    if (bc::Node* field = object.child("full_name"))
        field->set_text("fx/" + shortName);
    setv(&object, "position", position);
    setv(&object, "rotation", zero);
    setv(&object, "scale", one);
    clients->kids.push_back(std::move(object));
    int index = (int)clients->kids.size() - 1;
    rebuild(editor, renderer);
    select_only(editor, {L_CLIENT, index});
    editor.log.status = "placed effect " + name;
    return index;
}

EffectDrop drop_effect(Editor& editor, Renderer& renderer, const std::string& name, FXMVECTOR rayOrigin,
                       FXMVECTOR rayDir) {
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst < 0) {
        editor.log.status = "no surface there";
        return DROP_NONE;
    }
    int spot = anom_spot_at(editor.project, editor.anomalies, hit.point);
    if (spot >= 0 && anom_set_particle(editor.project, editor.anomalies, spot, name))
        return DROP_SPOT;
    float position[3] = {hit.point.x, hit.point.y, hit.point.z};
    return place_effect(editor, renderer, name, position, "Drag in " + name) >= 0 ? DROP_PLACED : DROP_NONE;
}

// The owner is the first two parts of the path ("weapon_modules/<module>").
static void collect_owners(const bc::Node& node, const std::string& path, int depth,
                           std::map<std::string, std::set<std::string>>& owners) {
    if (node.kind() == bc::STRING) {
        std::string text = node.text();
        if (text.rfind("fx/", 0) == 0)
            owners[text].insert(path);
        return;
    }
    for (const bc::Node& kid : node.kids)
        collect_owners(kid, depth < 2 ? (path.empty() ? kid.name : path + "/" + kid.name) : path, depth + 1, owners);
}
std::map<std::string, std::vector<std::string>> weapon_effects(const Vfs& vfs) {
    std::map<std::string, std::vector<std::string>> byEffect;
    std::vector<uint8_t> fileBytes;
    if (!vfs.read("gameplay/game.options", fileBytes))
        return byEffect;
    std::map<std::string, std::set<std::string>> owners;
    try {
        collect_owners(bc::load(fileBytes), "", 0, owners);
    } catch (...) {
        return byEffect;
    }
    for (const auto& [effect, names] : owners)
        byEffect[effect].assign(names.begin(), names.end());
    return byEffect;
}
