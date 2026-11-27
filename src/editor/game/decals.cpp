#include "game/decals.h"
#include "core/nodes.h"

// As the game reads decal numbers: a float as it is, any other number as a signed 32-bit int (so the files' u32
// 4294967206 is -90).
float field_degrees(const bc::Node* field, float fallback) {
    if (!field)
        return fallback;
    if (field->kind() == bc::FLOAT)
        return field->as_float();
    return field->kind() == bc::INT ? (float)field->as_int() : fallback;
}

// The game loader's defaults. The terrain and particle projection flags never reach the game's renderer.
Decal read_decal(const bc::Node& object) {
    Decal decal;
    decal.material = gets(&object, "decal_material");
    decal.width = getf(&object, "decal_width", 1);
    decal.height = getf(&object, "decal_height", 1);
    decal.depth = getf(&object, "decal_far_distance", 1);
    decal.clipAngle = field_degrees(object.child("clip_angle"), -90);
    decal.alphaAngle = field_degrees(object.child("alpha_angle"), -90);
    decal.priority = (int)getf(&object, "draw_priority", 0);
    bool onStatic = getf(&object, "projection_on_static_geometry", 1) != 0;
    bool onSkeleton = getf(&object, "projection_on_skeleton_geometry", 1) != 0;
    bool onFoliage = getf(&object, "projection_on_foliage_geometry", 0) != 0;
    decal.surfaces =
        (onStatic ? SURFACE_STATIC : 0) | (onSkeleton ? SURFACE_SKELETON : 0) | (onFoliage ? SURFACE_FOLIAGE : 0);
    getv(&object, "position", &decal.position.x);
    getv(&object, "rotation", &decal.rotation.x);
    return decal;
}

// Maps the -1..1 cube onto the decal's box: width x height wide, reaching depth metres from the position along the
// local +z (the projection axis).
XMMATRIX decal_box_to_world(const Decal& decal) {
    return XMMatrixTranslation(0, 0, 1) * XMMatrixScaling(decal.width * 0.5f, decal.height * 0.5f, decal.depth * 0.5f) *
           rotation_of(&decal.rotation.x) * XMMatrixTranslation(decal.position.x, decal.position.y, decal.position.z);
}
XMFLOAT3 decal_box_point(const Decal& decal, XMFLOAT3 world) {
    XMMATRIX toBox = XMMatrixInverse(nullptr, decal_box_to_world(decal));
    XMFLOAT3 boxPoint;
    XMStoreFloat3(&boxPoint, XMVector3TransformCoord(XMLoadFloat3(&world), toBox));
    return boxPoint;
}
// The local +y is the texture's top, as in the game's per-instance constants.
XMFLOAT2 decal_box_uv(XMFLOAT3 boxPoint) {
    return {boxPoint.x * 0.5f + 0.5f, 0.5f - boxPoint.y * 0.5f};
}
bool inside_decal_box(XMFLOAT3 boxPoint) {
    return fabsf(boxPoint.x) <= 1 && fabsf(boxPoint.y) <= 1 && fabsf(boxPoint.z) <= 1;
}

// 0.69 never passes the angles on to the shader, so every decal draws with both cutoffs at 0.
// Had they arrived: fadeStart = alpha_angle / 90, clipAbove = clip_angle / 90.
DecalCutoffs decal_cutoffs(const Decal&) {
    return {0, 0};
}
// As deferred_decal_default.ps: discarded under 0.0001 or at or below clipAbove, else saturate(cosine - fadeStart).
float decal_fade(float cosine, const DecalCutoffs& cutoffs) {
    if (cosine < 0.0001f || cosine <= cutoffs.clipAbove)
        return 0;
    return std::clamp(cosine - cutoffs.fadeStart, 0.f, 1.f);
}

void decal_bounds(const Decal& decal, XMFLOAT3& boundsMin, XMFLOAT3& boundsMax) {
    BoundingBox box({0, 0, 0}, {1, 1, 1});
    box.Transform(box, decal_box_to_world(decal));
    boundsMin = {box.Center.x - box.Extents.x, box.Center.y - box.Extents.y, box.Center.z - box.Extents.z};
    boundsMax = {box.Center.x + box.Extents.x, box.Center.y + box.Extents.y, box.Center.z + box.Extents.z};
}
// The editor's rule for tiny far meshes (radius under 0.002 of the distance, about a pixel); the game culls decals
// by the frustum only, this keeps the editor's pass cheap.
bool decal_too_small(const Decal& decal, XMFLOAT3 camera) {
    float radius = 0.5f * sqrtf(decal.width * decal.width + decal.height * decal.height);
    float dx = decal.position.x - camera.x, dy = decal.position.y - camera.y, dz = decal.position.z - camera.z;
    return radius / std::max(sqrtf(dx * dx + dy * dy + dz * dz), 1.f) < 0.002f;
}
// Lower draw_priority first, so a higher one draws over it; equal priorities keep the map's order.
void sort_by_priority(std::vector<std::pair<int, int>>& order) {
    std::sort(order.begin(), order.end());
}
