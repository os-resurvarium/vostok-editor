// The game's models in vertex and index buffers, with a CPU copy for picking.
#pragma once
#include "core/common.h"
#include "render/materials.h"

struct Surface {
    ID3D11Buffer *vertexBuffer = nullptr, *indexBuffer = nullptr;
    UINT indexCount = 0;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_R16_UINT;
    Material* mat = nullptr;  // load_surface sets it (the renderer's default material when the model names none)
};

struct Model {
    std::vector<Surface> surfaces;
    XMFLOAT3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
    std::vector<XMFLOAT3> positions;
    std::vector<uint32_t> indices;  // CPU copy for picking
    bool collision = false, walker = false;
};

// collision: bullets and objects; walker: players. They decide a placed or swapped mesh's collision objects.
struct CollisionKinds {
    bool collision = false, walker = false;
};

// A prefab's models in its ghost and its thumbnail.
struct ModelPlacement {
    std::string model;
    XMFLOAT4X4 world;
};

// Must match the model shaders' VSIn.
struct GpuVertex {
    float position[3], normal[3], tangent[3], binormal[3], uv[2];
    uint32_t color;
};

// indexData points into the file's bytes, indexSize bytes per index.
struct MeshData {
    std::vector<GpuVertex> vertices;
    std::vector<uint32_t> indices;
    const uint8_t* indexData = nullptr;
    uint32_t indexSize = 0;
};

// Loaded one surface at a time (load_model_part), so a thumbnail can spread a big model over several frames.
struct ModelParts {
    std::string folder;
    std::vector<std::pair<std::string, std::string>> surfaces;
};

// Separate caches, so a thumbnail's model leaves nothing loaded behind.
struct AssetCaches {
    std::unordered_map<std::string, std::unique_ptr<Model>> models;
    std::unordered_map<std::string, std::unique_ptr<Material>> materials;
    std::unordered_map<std::string, ID3D11ShaderResourceView*> textures;
};

// While it lives, the renderer loads into `caches` (textures at most maxTextureSize) instead of its own.
struct UseCaches {
    UseCaches(Renderer& owner, AssetCaches& used, int maxTextureSize);
    ~UseCaches();
    UseCaches(const UseCaches&) = delete;
    UseCaches& operator=(const UseCaches&) = delete;

private:
    Renderer& renderer;
    AssetCaches& caches;
    int savedMaxTextureSize = 0;
};

bool decode_mesh(const std::vector<uint8_t>& bytes, bool vertexBlend, MeshData& mesh);
void add_surface(const Renderer& renderer, Model& model, const MeshData& mesh, Material* mat);
Model* model(Vfs& vfs, Renderer& renderer, const std::string& name);
CollisionKinds model_collision_kinds(const Vfs& vfs, const std::string& name);
ModelParts model_parts(const Vfs& vfs, const std::string& name, int lod = -1);
void load_model_part(Vfs& vfs, Renderer& renderer, Model& loaded, const ModelParts& parts, size_t part);
void finish_model(const Vfs& vfs, Model& loaded, const ModelParts& parts);
void release_model(Model& loaded);
void release_caches(Renderer& renderer, AssetCaches& caches);
std::vector<std::string> lod_surfaces(const bc::Node& settings);
std::vector<std::vector<std::string>> lod_lists(const bc::Node& settings);
void unpack_dir(float packed, float* out);
void release_assets(Renderer& renderer);
