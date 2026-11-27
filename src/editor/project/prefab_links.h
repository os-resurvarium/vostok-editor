// Prefab logic on the project tree only: no files, UI or renderer.
#pragma once
#include "core/common.h"
#include "project/prefab_format.h"
#include "project/selection.h"

struct Project;

// rotation in radians, as rotation_of reads it.
struct ObjectTransform {
    float position[3] = {0, 0, 0}, rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
};

// turn: a rotation matrix; scale: uniform; position: where the pivot stands.
struct PrefabFrame {
    XMFLOAT4X4 turn{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float scale = 1;
    XMFLOAT3 position{0, 0, 0};
};

// instance is unique in the map; a mesh's collision copies have key "<key>/collision". An empty prefab: not linked.
struct PrefabLink {
    std::string prefab;
    int instance = 0;
    std::string key;
    int revision = 0;
};

struct PlacedObject {
    std::string key;
    int list = 0;
    bc::Node node;
};

struct CopyObject {
    std::string key;
    Sel at;
    const bc::Node* node = nullptr;
};

// added: indices into the expected objects; changed: each with the expected object it must become.
struct CopyDiff {
    std::vector<int> added;
    std::vector<Sel> removed;
    std::vector<std::pair<Sel, int>> changed;
    bool empty() const {
        return added.empty() && removed.empty() && changed.empty();
    }
};

ObjectTransform read_transform(const bc::Node& object);
void write_transform(bc::Node& object, const ObjectTransform& transform);
XMFLOAT3 ground_centre(const std::vector<std::pair<XMFLOAT3, XMFLOAT3>>& boxes);
PrefabFrame frame_at(XMFLOAT3 position, const float rotation[3], float scale);
PrefabFrame frame_between(const ObjectTransform& local, const ObjectTransform& world);
ObjectTransform frame_apply(const PrefabFrame& frame, const ObjectTransform& local);
ObjectTransform frame_remove(const PrefabFrame& frame, const ObjectTransform& world);
PrefabLink read_link(const bc::Node* object);
void write_link(bc::Node& object, const PrefabLink& link);
void remove_link(bc::Node& object);
std::map<int, std::vector<CopyObject>> linked_copies(const Project& project, const std::string& prefab);
int next_instance(const Project& project);
std::vector<PlacedObject> expand_prefab(const Prefab& prefab, const PrefabFrame& frame, const Project& project,
                                        const std::function<CollisionKinds(const std::string&)>& modelKinds);
PrefabFrame copy_frame(const Prefab& prefab, const std::vector<CopyObject>& objects);
bool same_placed(const bc::Node& existing, const bc::Node& expected);
CopyDiff diff_copy(const std::vector<PlacedObject>& expected, const std::vector<CopyObject>& current);
bc::Node merged_object(const bc::Node& existing, const bc::Node& expected);
