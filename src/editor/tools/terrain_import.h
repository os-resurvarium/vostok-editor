// Terrain import: a heightmap into tiled ground models with collision.
#pragma once
#include "core/common.h"
#include "tools/terrain_paint.h"

struct Img;
struct SceneOptions;

struct TerrainLayer {
    std::string name, albedo, normal, weights, heightTexture,
        surface = "ground", slot /* the layer whose texture this one uses in the layered material */,
        fallback /* the slot that takes its weight in a tile that cannot keep it */;
    int channel = 0;
    float tile = 4, tint[3] = {1, 1, 1};  // tile: metres per texture repeat; tint is stored b g r
    TerrainRule rule;
};

struct TerrainSpec {
    std::string heightmap;
    int columns = 0, rows = 0;
    bool bigEndian = false, flipRows = false, transpose = false;
    float size[2] = {512, 512}, height[2] = {0, 100}, origin[3] = {0, 0, 0}, tile = 64, spacing = 1;
    int texels = 1024;
    // "near": x0 z0 x1 z1 (terrain metres); tiles outside it use "texels_far" and "spacing_far".
    float nearArea[4] = {0, 0, 0, 0}, spacingFar = 0;
    int texelsFar = 0;
    int normalTexels = 0;  // "normal_texels": the normal map's own size (0 = as the colour)
    bool layered = false;
    int maskTexels = 256;  // "material": "layered": the game's layered terrain material, "mask_texels" per tile
    float region[4] = {0, 0, 0, 0};  // "region": x0 z0 x1 z1 (terrain metres): re-bake only these tiles
    std::string detailAlbedo, detailNormal;
    float detailRepeat = 2, detailNormalRepeat = 2.7f, detailLerp = 0.35f, detailNormalScale = 1.5f;
    bool collisionFar = true;  // "collision_far": false: tiles outside "near" get no collision
    std::vector<TerrainLayer> layers;
    TerrainLook look;
};

bool terrain_heights(TerrainSpec& spec, std::vector<float>& heights, std::string& err);
std::string terrain_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                           const SceneOptions& sceneOptions, bool& ok);
float terrain_sample(const Img& image, float texU, float texV, int channel, bool wrap);
bool terrain_spec(const fs::path& file, TerrainSpec& spec, std::string& err);
