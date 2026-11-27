#pragma once
#include "core/common.h"

struct ImpGameMat {
    const char* name;
    int id;
};

static const ImpGameMat kImpGameMats[] = {
    {"concrete", 19},  {"brick", 31},     {"stone", 21},       {"metall_thick", 18}, {"metall_thin", 17},
    {"metal_car", 46}, {"wood_thin", 35}, {"wood_silent", 13}, {"wood_tree", 43},    {"ground", 9},
    {"gravel", 22},    {"grass", 25},     {"sand", 77},        {"asphalt", 20},      {"plastic", 28},
    {"glass", 29},     {"cloth", 33},     {"rubber", 34}};

// BGRA8, top row first; alpha: whether any pixel is see-through.
struct Img {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    bool alpha = false;
};

struct ImpVert {
    float position[3], normal[3], uv[2];
};

struct ImpSurf {
    std::string name;
    std::vector<ImpVert> vertices;
    std::vector<uint32_t> indices;             // engine space, clockwise
    std::string albedo, normal, rough, metal;  // image sources: a file path, or "#<k>" = ImpScene::embedded[k]
    int roughCh = 1, metalCh = 0;              // channel of the source image (0 b, 1 g, 2 r)
    bool roughIsSmooth = false;
    float color[4] = {1, 1, 1, 1};
    bool alphaTest = false, twoSided = false;
    std::string materialKey;  // scene import: the source material, written once (ImpOptions::materialPool)
    bool alphaAuto = false;   // OBJ / FBX: cutout or not decided by the texture's alpha (img_cutout)
    std::string gameMaterial;
    int gameMaterialId = 0;  // collision surface type; empty = ImpOptions' (or guessed, autoSurface)
    int lod = 0;             // the model's detail level (0..2) this surface draws at; collision from the coarsest
    std::string detailAlbedo, detailNormal;  // game textures tiled over the surface (terrain: crisp ground up close)
    // The game's layered terrain material instead of own textures (imp_layered_material): up to five game textures,
    // layer 0 the base; the mask's r g b a = the weights of layers 1-4; the mesh uv is in metres.
    struct Layer {
        std::string albedo, normal, smoothness;
        float tile = 0.5f, color[3] = {1, 1, 1};
    };
    std::vector<Layer> layers;
    Img layerMask;
    float layerMaskTile = 1;
    // Detail textures: repeats per uv unit, blend, bump strength.
    float detailTile = 0, detailNormalTile = 0, detailLerp = 0.5f, detailNormalScale = 1;
};

struct ImpScene {
    std::vector<ImpSurf> surf;
    std::vector<std::vector<uint8_t>> embedded;
    std::string err, note;
    float lodSwitch[3] = {-1, -1, -1};  // scene meshes: extras.lod_switch, the model's own (ImpOptions::lodSwitch)
    bool collision = true;              // scene meshes: extras.collision false = none (a far proxy)
};

struct ImpOptions {
    float scale = 1;
    bool zUp = false, flipGreen = false, collision = true, flipWinding = false;
    int maxTexture = 2048;
    std::string gameMaterial = "concrete";
    int gameMaterialId = 19;
    std::map<std::string, std::string>* materialPool = nullptr;  // scene import: materialKey -> material path written
    bool collisionSkipAlpha = false;  // plants: alpha-tested surfaces (leaves) do not collide
    bool autoSurface = false;         // guess each surface's type from its material name
    // lod_switching param0..2: the screen size at which LOD1, LOD2 and culling start; < 0: the template's.
    float lodSwitch[3] = {-1, -1, -1};
};
