#include "project/edits.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/models.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

std::string base_model(const std::string& collision_name) {
    std::string name = collision_name;
    if (name.rfind("resources/", 0) == 0)
        name = name.substr(10);
    if (name.rfind("models/", 0) == 0)
        name = name.substr(7);
    auto cut = name.find(".model/");
    return cut == std::string::npos ? name : name.substr(0, cut);
}
static bool same3(const float* first, const float* second) {
    return fabsf(first[0] - second[0]) < 1e-3f && fabsf(first[1] - second[1]) < 1e-3f &&
           fabsf(first[2] - second[2]) < 1e-3f;
}
std::string object_model(const bc::Node* object) {
    return base_model(gets(object, "model_name"));
}
std::vector<int> paired_collision(Editor& editor, int visual) {
    return editor.syncCollision ? paired_collision(editor.project, visual) : std::vector<int>{};
}
// The caller compares the models.
static bool same_place(const bc::Node& mesh, const bc::Node& collision) {
    float position[3], rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
    float collisionPosition[3], collisionRotation[3] = {0, 0, 0}, collisionScale[3] = {1, 1, 1};
    if (!getv(&mesh, "position", position) || !getv(&collision, "position", collisionPosition))
        return false;
    getv(&mesh, "rotation", rotation);
    getv(&mesh, "scale", scale);
    getv(&collision, "rotation", collisionRotation);
    getv(&collision, "scale", collisionScale);
    return same3(position, collisionPosition) && same3(rotation, collisionRotation) && same3(scale, collisionScale);
}
std::vector<int> paired_collision(const Project& project, int visual) {
    std::vector<int> out;
    const bc::Node* mesh = obj(project, L_VISUAL, visual);
    const bc::Node* collisions = list_node(project, L_COLLISION);
    if (!mesh || !collisions)
        return out;
    std::string modelName = gets(mesh, "model_name");
    for (int index = 0; index < (int)collisions->kids.size(); index++) {
        const bc::Node& collision = collisions->kids[index];
        if (base_model(gets(&collision, "model_name")) == modelName && same_place(*mesh, collision))
            out.push_back(index);
    }
    return out;
}
// Sorts the collision objects by model once, so a big prefab does not scan them once per mesh.
std::map<int, std::vector<int>> paired_collisions(const Project& project, const std::vector<int>& visuals) {
    std::map<int, std::vector<int>> pairs;
    const bc::Node* collisions = list_node(project, L_COLLISION);
    std::unordered_map<std::string, std::vector<int>> byModel;
    for (int index = 0; collisions && index < (int)collisions->kids.size(); index++)
        byModel[base_model(gets(&collisions->kids[index], "model_name"))].push_back(index);
    for (int visual : visuals) {
        const bc::Node* mesh = obj(project, L_VISUAL, visual);
        auto candidates = mesh ? byModel.find(gets(mesh, "model_name")) : byModel.end();
        if (candidates == byModel.end())
            continue;
        for (int index : candidates->second)
            if (same_place(*mesh, collisions->kids[index]))
                pairs[visual].push_back(index);
    }
    return pairs;
}
void set_transform(Project& project, Vfs& vfs, Renderer& renderer, const Sel& selection, const float position[3],
                   const float rotation[3], const float scale[3], const std::vector<int>& pairs) {
    bc::Node* object = obj(project, selection.list, selection.index);
    if (!object)
        return;
    setv(object, "position", position);
    setv(object, "rotation", rotation);
    setv(object, "scale", scale);
    refresh(project, vfs, renderer, selection.list, selection.index);
    if (selection.list == L_VISUAL)
        for (int collisionIndex : pairs) {
            bc::Node* collision = obj(project, L_COLLISION, collisionIndex);
            setv(collision, "position", position);
            setv(collision, "rotation", rotation);
            setv(collision, "scale", scale);
            refresh(project, vfs, renderer, L_COLLISION, collisionIndex);
        }
}
// guid_path ends in 12 hex digits and '>'; only the digits change.
void fresh_guid(bc::Node& object) {
    bc::Node* guid = object.child("guid_path");
    if (!guid)
        return;
    std::string text = guid->text();
    if (text.size() < 13)
        return;
    char hex[13];
    uint64_t random = ((uint64_t)rand() << 32) ^ ((uint64_t)rand() << 16) ^ (uint64_t)rand() ^ GetTickCount64();
    snprintf(hex, sizeof hex, "%012llx", (unsigned long long)(random & 0xffffffffffffULL));
    guid->set_text(text.substr(0, text.size() - 13) + hex + ">");
}
static CollisionKinds collision_kinds(const Editor& editor, const Model& placed) {
    return {placed.collision, placed.walker && !editor.placeNoWalker};
}
// Each copies an existing entry of its kind; none when the map has no such entry.
std::vector<CollisionCopy> collision_copies(const Project& project, const std::string& name, CollisionKinds kinds,
                                            const float position[3], const float rotation[3], const float scale[3]) {
    const bc::Node* collisions = list_node(project, L_COLLISION);
    std::vector<CollisionCopy> copies;
    for (const char* kind : {"collision", "walker_collision"}) {
        bool wanted = std::string(kind) == "collision" ? kinds.collision : kinds.walker;
        if (!collisions || !wanted)
            continue;
        std::string suffix = std::string(".model/") + kind;
        const bc::Node* templateEntry = nullptr;
        for (auto& entry : collisions->kids) {
            std::string entryName = gets(&entry, "model_name");
            if (entryName.size() > suffix.size() &&
                entryName.compare(entryName.size() - suffix.size(), suffix.size(), suffix) == 0) {
                templateEntry = &entry;
                break;
            }
        }
        if (!templateEntry)
            continue;
        bc::Node collision = *templateEntry;
        strip_editor_fields(collision);
        if (bc::Node* nameNode = collision.child("model_name"))
            nameNode->set_text("resources/models/" + name + suffix);
        setv(&collision, "position", position);
        setv(&collision, "rotation", rotation);
        setv(&collision, "scale", scale);
        copies.push_back({kind, std::move(collision)});
    }
    return copies;
}
int add_collision_copies(Project& project, const std::string& name, CollisionKinds kinds, const float position[3],
                         const float rotation[3], const float scale[3]) {
    std::vector<CollisionCopy> copies = collision_copies(project, name, kinds, position, rotation, scale);
    bc::Node* collisions = list_node(project, L_COLLISION);
    for (CollisionCopy& copy : copies)
        collisions->kids.push_back(std::move(copy.node));
    return (int)copies.size();
}
// undo false: inside the caller's command. Returns the index in render_visuals, or -1.
int place_model(Editor& editor, Renderer& renderer, const std::string& name, const float position[3],
                bool with_collision, const float* rot, const float* scl, bool undo, bool rebuildNow) {
    bc::Node* visuals = list_node(editor.project, L_VISUAL);
    if (!visuals || visuals->kids.empty()) {
        editor.log.status = "no render_visuals template";
        return -1;
    }
    Model* placed = model(editor.vfs, renderer, name);
    if (placed->surfaces.empty()) {
        editor.log.status = "model has no static mesh: " + name;
        return -1;
    }
    if (undo)
        begin_command(editor.project, "Place " + name);
    else
        editor.project.dirty = true;
    bc::Node mesh = visuals->kids[0];
    float rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
    if (rot)
        memcpy(rotation, rot, sizeof rotation);
    if (scl)
        memcpy(scale, scl, sizeof scale);
    fresh_guid(mesh);
    strip_editor_fields(mesh);  // a new object, not a copy of the template's editor state
    if (bc::Node* nameNode = mesh.child("model_name"))
        nameNode->set_text(name);
    setv(&mesh, "position", position);
    setv(&mesh, "rotation", rotation);
    setv(&mesh, "scale", scale);
    visuals->kids.push_back(mesh);
    int added = with_collision ? add_collision_copies(editor.project, name, collision_kinds(editor, *placed), position,
                                                      rotation, scale)
                               : 0;
    editor.log.status = "placed " + name + (added ? " with collision (map checksum changes)" : " (render only)");
    if (rebuildNow)
        rebuild(editor, renderer);  // a batch (scene import) rebuilds once at its end
    return (int)visuals->kids.size() - 1;
}

void drop_to_ground(Editor& editor, Renderer& renderer) {
    auto selection = sel_list(editor);
    bool begun = false;
    int count = 0;
    for (auto& selected : selection) {
        bc::Node* object = obj(editor.project, selected.list, selected.index);
        float position[3], rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
        if (!object || !getv(object, "position", position))
            continue;
        getv(object, "rotation", rotation);
        getv(object, "scale", scale);
        Inst* instance = inst_of(editor.project, selected.list, selected.index);
        float lift = instance ? position[1] - instance->wmin.y : 0;
        Hit hit = pick(editor,
                       XMVectorSet(position[0], std::max(position[1], instance ? instance->wmax.y : position[1]) + 0.5f,
                                   position[2], 1),
                       XMVectorSet(0, -1, 0, 0), selected.list, selected.index, true);
        if (hit.inst < 0)
            continue;
        if (!begun) {
            begin_command(editor.project, "Drop to ground");
            begun = true;
        }
        auto pairs = selected.list == L_VISUAL ? paired_collision(editor, selected.index) : std::vector<int>{};
        position[1] = hit.point.y + lift;
        set_transform(editor.project, editor.vfs, renderer, selected, position, rotation, scale, pairs);
        count++;
    }
    editor.log.status = count ? "dropped " + std::to_string(count) + " to the ground" : "nothing below";
}

// Meshes with paired collision get the new model's collision kinds in their place. The caller begins the command.
ReplaceCount replace_in_project(Project& project, const std::vector<Sel>& objects, const std::string& name,
                                CollisionKinds kinds, bool withCollision) {
    ReplaceCount count;
    std::vector<int> oldPairs;
    for (const Sel& object : objects) {
        bc::Node* mesh = object.list == L_VISUAL ? obj(project, L_VISUAL, object.index) : nullptr;
        bc::Node* modelName = mesh ? mesh->child("model_name") : nullptr;
        if (!modelName || modelName->text().empty()) {
            count.skipped++;
            continue;
        }
        std::vector<int> pairs = withCollision ? paired_collision(project, object.index) : std::vector<int>{};
        float position[3] = {0, 0, 0}, rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
        getv(mesh, "position", position);
        getv(mesh, "rotation", rotation);
        getv(mesh, "scale", scale);
        modelName->set_text(name);
        if (!pairs.empty())  // the new copies go to the end: the old pairs' indices stay valid
            add_collision_copies(project, name, kinds, position, rotation, scale);
        oldPairs.insert(oldPairs.end(), pairs.begin(), pairs.end());
        count.replaced++;
    }
    std::sort(oldPairs.rbegin(), oldPairs.rend());
    oldPairs.erase(std::unique(oldPairs.begin(), oldPairs.end()), oldPairs.end());
    if (bc::Node* collisions = list_node(project, L_COLLISION))
        for (int index : oldPairs)
            collisions->kids.erase(collisions->kids.begin() + index);
    return count;
}

ReplaceCount replace_models(Editor& editor, Renderer& renderer, const std::vector<Sel>& objects,
                            const std::string& name) {
    Model* replacement = model(editor.vfs, renderer, name);
    int meshes = 0;
    for (const Sel& object : objects)
        meshes += object.list == L_VISUAL && !object_model(obj(editor.project, object.list, object.index)).empty();
    if (replacement->surfaces.empty() || meshes == 0) {
        editor.log.status = replacement->surfaces.empty() ? "model has no static mesh: " + name
                                                          : "nothing to replace: no mesh selected";
        return {0, (int)objects.size()};
    }
    size_t collisionsBefore =
        list_node(editor.project, L_COLLISION) ? list_node(editor.project, L_COLLISION)->kids.size() : 0;
    begin_command(editor.project, "Replace with " + name);
    ReplaceCount count =
        replace_in_project(editor.project, objects, name, collision_kinds(editor, *replacement), editor.syncCollision);
    rebuild(editor, renderer);
    std::vector<Sel> kept;
    bool collisionsMoved = list_node(editor.project, L_COLLISION) &&
                           list_node(editor.project, L_COLLISION)->kids.size() != collisionsBefore;
    for (const Sel& selected : editor.selSet)
        if (!(collisionsMoved && selected.list == L_COLLISION))
            kept.push_back(selected);
    select_set(editor, kept);
    editor.log.status = "replaced " + std::to_string(count.replaced) + " with " + name +
                        (count.skipped ? " (" + std::to_string(count.skipped) + " without a model left alone)" : "");
    return count;
}
