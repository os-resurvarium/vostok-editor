// One model at a time, a LOD of it loaded a surface per step into caches of its own; it draws only when the pane
// shows it and what it shows changed.
#pragma once
#include "browser/asset_index.h"
#include "browser/orbit.h"
#include "game/collision_read.h"
#include "render/models.h"
#include "render/preview_target.h"

// PB_MAP: the open map's light; the others a studio light.
enum PreviewBackground {
    PB_GREY,
    PB_SKY,
    PB_MAP
};

struct PreviewOptions {
    bool autoRotate = true, wireframe = false, collision = false, bounds = false, human = false;
    int lod = 0;
    PreviewBackground background = PB_GREY;
};

// sh: the ambient light (SH9); background: linear.
struct PreviewLight {
    XMFLOAT3 sun{0, 1, 0}, sunColor{0, 0, 0};
    float exposure = 1;
    XMFLOAT4 sh[9] = {};
    float background[4] = {0, 0, 0, 1};
};

// collisionFor: the model the collision triangles were made for; drawn: the state the picture shows.
struct ModelPreview {
    std::string name;
    int lod = -1;
    ModelParts parts;
    bool partsRead = false, loaded = false;
    size_t nextPart = 0;
    Model model;
    AssetCaches caches;
    ID3D11Buffer* collision = nullptr;
    UINT collisionVertices = 0;
    std::string collisionFor;
    PreviewTarget target;
    std::string drawn;
    ID3D11RasterizerState* wireState = nullptr;
    double drawMs = 0, worstDrawMs = 0, worstLoadMs = 0;
};

// kHumanHeight: the scale figure's height in metres.
static const int kPreviewTextureSize = 512;
static const float kHumanHeight = 1.8f;

void preview_show(Renderer& renderer, ModelPreview& preview, const std::string& name, int lod);
bool preview_load(Vfs& vfs, Renderer& renderer, ModelPreview& preview, Deadline deadline);
void preview_set_collision(Renderer& renderer, ModelPreview& preview, const CollisionMesh& mesh,
                           const std::vector<uint32_t>& faceColours);
ID3D11ShaderResourceView* preview_draw(Renderer& renderer, ModelPreview& preview, const Orbit& orbit,
                                       const PreviewOptions& options, const PreviewLight& light, int size);
PreviewLight studio_light(PreviewBackground background);
void human_bounds(const Model& model, XMFLOAT3& low, XMFLOAT3& high);
void preview_release(Renderer& renderer, ModelPreview& preview);
