#pragma once
#include "core/common.h"

// One bit per surface kind; the editor's opaque pass writes each pixel's kind into the stencil.
// Not confirmed against the game: terrain meshes count as static geometry.
enum SurfaceBits : uint8_t {
    SURFACE_STATIC = 1,
    SURFACE_FOLIAGE = 2,
    SURFACE_SKELETON = 4,
    SURFACE_ALL = 7
};

// Sizes in metres, angles in degrees, rotation in radians; the object's scale is not used.
// 0.69 reads the angles but draws without them (decal_cutoffs).
struct Decal {
    std::string material;
    float width = 1, height = 1, depth = 1;
    float clipAngle = -90, alphaAngle = -90;
    uint8_t surfaces = SURFACE_STATIC | SURFACE_SKELETON;
    int priority = 0;
    XMFLOAT3 position{0, 0, 0}, rotation{0, 0, 0};
};

// Cosines between the surface normal and the way back along the projection axis: at or below clipAbove nothing
// draws, the opacity is saturate(cosine - fadeStart).
struct DecalCutoffs {
    float fadeStart = 0, clipAbove = 0;
};

Decal read_decal(const bc::Node& object);
float field_degrees(const bc::Node* field, float fallback);
XMMATRIX decal_box_to_world(const Decal& decal);
XMFLOAT3 decal_box_point(const Decal& decal, XMFLOAT3 world);
XMFLOAT2 decal_box_uv(XMFLOAT3 boxPoint);
bool inside_decal_box(XMFLOAT3 boxPoint);
DecalCutoffs decal_cutoffs(const Decal& decal);
float decal_fade(float cosine, const DecalCutoffs& cutoffs);
void decal_bounds(const Decal& decal, XMFLOAT3& boundsMin, XMFLOAT3& boundsMax);
bool decal_too_small(const Decal& decal, XMFLOAT3 camera);
void sort_by_priority(std::vector<std::pair<int, int>>& order);
