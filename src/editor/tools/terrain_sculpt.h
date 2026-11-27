// Ground sculpting: the Ground window and its brush.
#pragma once
#include "core/common.h"

enum {
    G_RAISE,
    G_LOWER,
    G_SMOOTH,
    G_FLATTEN,
    G_BLEND
};

// One editable file of a ground piece: a render surface (converted_model) or a collision mesh (vertices).
struct TerrFile {
    std::string path;
    uint32_t vertexOffset = 0, vertexCount = 0, stride = 0;
    // bytes: the render surface's normals are 4 bytes, not one packed float.
    bool render = false, bytes = false;
    uint32_t indexOffset = 0, indexCount = 0, indexBytes = 0, boundsOffset = 0;
};

struct TerrPiece {
    std::string model;
    XMFLOAT4X4 world;
    float scaleY = 1;
    std::vector<TerrFile> files;
};

// snap: the files before the stroke in progress; they join its undo command when it ends.
struct Terrain {
    std::vector<TerrPiece> pieces;
    std::string collectedFor;
    std::set<std::string> dirty, extra;
    bool stroke = false, hitOk = false;
    XMFLOAT3 hit{};
    float radius = 6, strength = 2, target = 0, blend = 1;
    int tool = G_RAISE;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> snap;
    std::string note;
};

void drop_model(Renderer& renderer, const std::string& name);
int terr_apply(Editor& editor, Renderer& renderer, XMFLOAT3 center, float dt, int tool);
void terr_collect(Editor& editor, bool force = false);
void terr_begin_stroke(Editor& editor, int tool);
void terr_end_stroke(Editor& editor);
bool terr_parse(Vfs& vfs, const std::string& path, TerrFile& file);
void terr_dir(const TerrFile& file, const uint8_t* vertex, int which, float* out);
void terr_set_dir(const TerrFile& file, uint8_t* vertex, int which, const float* direction);
std::string terr_tag(const Project& project);
int terr_save(Settings& settings, Vfs& vfs, Terrain& terrain, const Project& project);
void terrain_lines(Editor& editor, Renderer& renderer);
bool terrain_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDirection);
void ui_ground(Editor& editor, Renderer& renderer, UiState& ui, float top);
