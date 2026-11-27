// The Models tab's details beyond the index, read a file at a time within the frame's budget (model_info_step).
#pragma once
#include "browser/asset_index.h"
#include "game/collision_read.h"

struct ModelLod {
    std::vector<std::string> surfaces;
    int triangles = 0;
};

// lods: most detailed first; faceTypes: per collision face name, the game material the settings give it, else the
// face name; nextStep: a surface's triangles in LOD order, then the collision.
struct ModelInfo {
    std::string name;
    std::vector<ModelLod> lods;
    std::vector<std::string> materials;
    CollisionMesh collision;
    std::vector<std::string> faceTypes;
    std::map<std::string, int> typeTriangles;
    std::unordered_map<std::string, std::string> faceMaterials;
    size_t nextStep = 0;
    bool done = false;
};

void model_info_start(ModelInfo& info, const Vfs& vfs, const std::string& name);
bool model_info_step(ModelInfo& info, const Vfs& vfs, Deadline deadline);
uint64_t texture_memory(int width, int height, const std::string& format);
std::string memory_text(uint64_t bytes);
uint32_t surface_colour(const std::string& surfaceType);
