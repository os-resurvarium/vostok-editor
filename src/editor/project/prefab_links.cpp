#include "project/prefab_links.h"
#include "core/nodes.h"
#include "project/editor_data.h"
#include "project/edits.h"
#include "project/project.h"

// Within these, an update keeps an object's own numbers, so repeated updates never drift by rounding.
static const float kPositionTolerance = 1e-3f;
static const float kTurnTolerance = 1e-4f;

static XMVECTOR load3(const float values[3]) {
    return XMVectorSet(values[0], values[1], values[2], 0);
}
static void store3(FXMVECTOR vector, float values[3]) {
    values[0] = XMVectorGetX(vector);
    values[1] = XMVectorGetY(vector);
    values[2] = XMVectorGetZ(vector);
}
ObjectTransform read_transform(const bc::Node& object) {
    ObjectTransform transform;
    getv(&object, "position", transform.position);
    getv(&object, "rotation", transform.rotation);
    getv(&object, "scale", transform.scale);
    return transform;
}
void write_transform(bc::Node& object, const ObjectTransform& transform) {
    setv(&object, "position", transform.position);
    setv(&object, "rotation", transform.rotation);
    setv(&object, "scale", transform.scale);
}
// A prefab is saved about this point, so it stands on the ground where it is placed.
XMFLOAT3 ground_centre(const std::vector<std::pair<XMFLOAT3, XMFLOAT3>>& boxes) {
    if (boxes.empty())
        return {0, 0, 0};
    XMFLOAT3 low = boxes[0].first, high = boxes[0].second;
    for (const auto& [boxLow, boxHigh] : boxes) {
        low = {std::min(low.x, boxLow.x), std::min(low.y, boxLow.y), std::min(low.z, boxLow.z)};
        high = {std::max(high.x, boxHigh.x), std::max(high.y, boxHigh.y), std::max(high.z, boxHigh.z)};
    }
    return {(low.x + high.x) / 2, low.y, (low.z + high.z) / 2};
}
PrefabFrame frame_at(XMFLOAT3 position, const float rotation[3], float scale) {
    PrefabFrame frame;
    XMStoreFloat4x4(&frame.turn, rotation_of(rotation));
    frame.scale = scale;
    frame.position = position;
    return frame;
}
PrefabFrame frame_between(const ObjectTransform& local, const ObjectTransform& world) {
    PrefabFrame frame;
    XMMATRIX turn = XMMatrixTranspose(rotation_of(local.rotation)) * rotation_of(world.rotation);
    XMStoreFloat4x4(&frame.turn, turn);
    float ratios = 0;
    int axes = 0;
    for (int axis = 0; axis < 3; axis++)
        if (fabsf(local.scale[axis]) > 1e-6f) {
            ratios += world.scale[axis] / local.scale[axis];
            axes++;
        }
    frame.scale = axes ? ratios / axes : 1;
    XMVECTOR moved = XMVector3TransformNormal(load3(local.position) * frame.scale, turn);
    XMStoreFloat3(&frame.position, load3(world.position) - moved);
    return frame;
}
ObjectTransform frame_apply(const PrefabFrame& frame, const ObjectTransform& local) {
    XMMATRIX turn = XMLoadFloat4x4(&frame.turn);
    ObjectTransform world;
    XMVECTOR position =
        XMVector3TransformNormal(load3(local.position) * frame.scale, turn) + XMLoadFloat3(&frame.position);
    store3(position, world.position);
    euler_upright(rotation_of(local.rotation) * turn, world.rotation);
    for (int axis = 0; axis < 3; axis++)
        world.scale[axis] = local.scale[axis] * frame.scale;
    return world;
}
ObjectTransform frame_remove(const PrefabFrame& frame, const ObjectTransform& world) {
    XMMATRIX back = XMMatrixTranspose(XMLoadFloat4x4(&frame.turn));
    float scale = fabsf(frame.scale) > 1e-6f ? frame.scale : 1;
    ObjectTransform local;
    XMVECTOR offset = load3(world.position) - XMLoadFloat3(&frame.position);
    store3(XMVector3TransformNormal(offset, back) / scale, local.position);
    euler_upright(rotation_of(world.rotation) * back, local.rotation);
    for (int axis = 0; axis < 3; axis++)
        local.scale[axis] = world.scale[axis] / scale;
    return local;
}

PrefabLink read_link(const bc::Node* object) {
    PrefabLink link;
    link.prefab = read_editor_text(object, kPrefabField);
    link.instance = read_editor_number(object, kPrefabInstanceField);
    link.key = read_editor_text(object, kPrefabKeyField);
    link.revision = read_editor_number(object, kPrefabRevisionField);
    return link;
}
void write_link(bc::Node& object, const PrefabLink& link) {
    write_editor_text(object, kPrefabField, link.prefab);
    write_editor_number(object, kPrefabInstanceField, link.instance);
    write_editor_text(object, kPrefabKeyField, link.key);
    write_editor_number(object, kPrefabRevisionField, link.revision);
}
void remove_link(bc::Node& object) {
    write_link(object, PrefabLink{});
}
std::map<int, std::vector<CopyObject>> linked_copies(const Project& project, const std::string& prefab) {
    std::map<int, std::vector<CopyObject>> copies;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (int index = 0; index < (int)objects->kids.size(); index++) {
                const bc::Node& object = objects->kids[index];
                if (read_editor_text(&object, kPrefabField) != prefab)
                    continue;
                PrefabLink link = read_link(&object);
                copies[link.instance].push_back({link.key, {list, index}, &object});
            }
    return copies;
}
int next_instance(const Project& project) {
    int highest = 0;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (const bc::Node& object : objects->kids)
                highest = std::max(highest, read_editor_number(&object, kPrefabInstanceField));
    return highest + 1;
}

// After each mesh come its collision copies, keyed "<key>/collision" and "<key>/walker_collision".
std::vector<PlacedObject> expand_prefab(const Prefab& prefab, const PrefabFrame& frame, const Project& project,
                                        const std::function<CollisionKinds(const std::string&)>& modelKinds) {
    std::vector<PlacedObject> placed;
    for (const PrefabObject& object : prefab.objects) {
        ObjectTransform transform = frame_apply(frame, read_transform(object.node));
        placed.push_back({object.key, object.list, object.node});
        write_transform(placed.back().node, transform);
        std::string model = object_model(&object.node);
        if (object.list != L_VISUAL || model.empty() || !(object.collision.collision || object.collision.walker))
            continue;
        CollisionKinds has = modelKinds(model);
        CollisionKinds kinds{object.collision.collision && has.collision, object.collision.walker && has.walker};
        for (CollisionCopy& copy :
             collision_copies(project, model, kinds, transform.position, transform.rotation, transform.scale))
            placed.push_back({object.key + "/" + copy.kind, L_COLLISION, std::move(copy.node)});
    }
    return placed;
}
// Read from the anchor: the prefab's first object the copy still has. One object moved alone (not the anchor) is
// put back by the next update.
PrefabFrame copy_frame(const Prefab& prefab, const std::vector<CopyObject>& objects) {
    for (const PrefabObject& object : prefab.objects)
        for (const CopyObject& copy : objects)
            if (copy.key == object.key)
                return frame_between(read_transform(object.node), read_transform(*copy.node));
    PrefabFrame frame;
    float position[3] = {0, 0, 0};
    if (!objects.empty() && getv(objects[0].node, "position", position))
        frame.position = {position[0], position[1], position[2]};
    return frame;
}

// Rotations are compared as matrices: different angles can give the same turn.
static bool same_transform(const ObjectTransform& first, const ObjectTransform& second) {
    for (int axis = 0; axis < 3; axis++)
        if (fabsf(first.position[axis] - second.position[axis]) > kPositionTolerance ||
            fabsf(first.scale[axis] - second.scale[axis]) > kTurnTolerance)
            return false;
    XMFLOAT4X4 firstTurn, secondTurn;
    XMStoreFloat4x4(&firstTurn, rotation_of(first.rotation));
    XMStoreFloat4x4(&secondTurn, rotation_of(second.rotation));
    for (int row = 0; row < 3; row++)
        for (int column = 0; column < 3; column++)
            if (fabsf(firstTurn.m[row][column] - secondTurn.m[row][column]) > kTurnTolerance)
                return false;
    return true;
}
// The value and count of a container, text or vector are left out: Save works them out again (a field made in the
// editor has none).
static bool same_field(const bc::Node& first, const bc::Node& second) {
    bool derived = first.container() || first.refdata();
    if (first.name != second.name || first.type != second.type || first.extra != second.extra ||
        (!derived && (first.val != second.val || first.count != second.count)) || first.data != second.data ||
        first.kids.size() != second.kids.size())
        return false;
    for (size_t index = 0; index < first.kids.size(); index++)
        if (!same_field(first.kids[index], second.kids[index]))
            return false;
    return true;
}
static bool own_field(const std::string& name) {
    return is_editor_field(name) || name == "guid_path" || name == "position" || name == "rotation" || name == "scale";
}
bool same_placed(const bc::Node& existing, const bc::Node& expected) {
    size_t compared = 0;
    for (const bc::Node& field : expected.kids) {
        if (own_field(field.name))
            continue;
        const bc::Node* found = existing.child(field.name);
        if (!found || !same_field(*found, field))
            return false;
        compared++;
    }
    size_t existingFields = std::count_if(existing.kids.begin(), existing.kids.end(),
                                          [](const bc::Node& field) { return !own_field(field.name); });
    return compared == existingFields && same_transform(read_transform(existing), read_transform(expected));
}
CopyDiff diff_copy(const std::vector<PlacedObject>& expected, const std::vector<CopyObject>& current) {
    std::map<std::string, int> byKey;
    for (int index = 0; index < (int)expected.size(); index++)
        byKey.emplace(expected[index].key, index);
    CopyDiff diff;
    std::set<std::string> kept;
    for (const CopyObject& object : current) {
        auto found = byKey.find(object.key);
        if (found == byKey.end() || expected[found->second].list != object.at.list || !kept.insert(object.key).second) {
            diff.removed.push_back(object.at);
            continue;
        }
        if (!same_placed(*object.node, expected[found->second].node))
            diff.changed.push_back({object.at, found->second});
    }
    for (int index = 0; index < (int)expected.size(); index++)
        if (!kept.count(expected[index].key))
            diff.added.push_back(index);
    return diff;
}
// Keeps the object's own transform while it equals the prefab's within the tolerances (no drift by rounding).
bc::Node merged_object(const bc::Node& existing, const bc::Node& expected) {
    bc::Node merged = expected;
    for (const bc::Node& field : existing.kids)
        if (is_editor_field(field.name) || field.name == "guid_path") {
            if (bc::Node* same = merged.child(field.name))
                *same = field;
            else
                merged.kids.push_back(field);
        }
    ObjectTransform own = read_transform(existing);
    if (same_transform(own, read_transform(expected)))
        write_transform(merged, own);
    return merged;
}
