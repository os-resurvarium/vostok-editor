// The game's converted models in vertex and index buffers, with a CPU copy for picking.
#include "render/models.h"
#include "render/materials.h"
#include "render/renderer.h"
#include "render/textures.h"

// Unpacks a direction stored in one float (g_stage_default.vs: frac(f * (1, 256, 65536)) * 2 - 1) and normalizes it.
void unpack_dir(float packed, float* out) {
    float scale[3] = {1.f, 256.f, 65536.f}, norm = 0;
    for (int axis = 0; axis < 3; axis++) {
        float part = packed * scale[axis];
        part -= floorf(part);
        out[axis] = part * 2 - 1;
        norm += out[axis] * out[axis];
    }
    norm = norm > 1e-12f ? 1.f / sqrtf(norm) : 0.f;
    for (int axis = 0; axis < 3; axis++)
        out[axis] *= norm;
}

// Into the shaders' layout; false when unreadable (no vertices or indices, a skinned mesh, an index past the
// vertices). vertexBlend: keep the vertex colours.
bool decode_mesh(const std::vector<uint8_t>& bytes, bool vertexBlend, MeshData& mesh) {
    // chunks: u32 type, u32 size, data. 3 = vertices (u32 count, count * stride), 4 = indices (u32 count, u16/u32),
    // 5/6 = skinning (skinned meshes: other vertex layout, not loaded), 110/111/114/115 = bounds and LOD data.
    size_t offset = 0;
    const uint8_t* vtx = nullptr;
    uint32_t vertexCount = 0, stride = 0, indexCount = 0;
    mesh = MeshData{};
    while (offset + 8 <= bytes.size()) {
        uint32_t chunkType = rd32(bytes, offset), chunkSize = rd32(bytes, offset + 4);
        if (chunkSize > bytes.size() - offset - 8)
            return false;
        if (chunkType == 3 && chunkSize >= 4) {
            vertexCount = rd32(bytes, offset + 8);
            if (vertexCount) {
                stride = (chunkSize - 4) / vertexCount;
                vtx = bytes.data() + offset + 12;
            }
        } else if (chunkType == 4 && chunkSize >= 4) {
            indexCount = rd32(bytes, offset + 8);
            if (indexCount) {
                mesh.indexSize = (chunkSize - 4) / indexCount;
                mesh.indexData = bytes.data() + offset + 12;
            }
        } else if (chunkType == 5)
            return false;
        offset += 8 + chunkSize;
    }
    if (!vtx || !mesh.indexData || stride < 28 || (mesh.indexSize != 2 && mesh.indexSize != 4))
        return false;
    // Convert the vertices: position, then normal, tangent and binormal (packed floats in 0.69, bytes in 0.47), uv.
    mesh.vertices.resize(vertexCount);
    bool packedFloats = true;  // 0.69: floats in [0, 1); 0.47: bytes (as floats: huge / NaN)
    for (uint32_t vertexIndex = 0; vertexIndex < std::min(vertexCount, 8u) && packedFloats; vertexIndex++) {
        float packedDirs[3];
        memcpy(packedDirs, vtx + (size_t)vertexIndex * stride + 12, 12);
        for (float value : packedDirs)
            if (!(value >= 0.f && value <= 1.f))
                packedFloats = false;
    }
    for (uint32_t vertexIndex = 0; vertexIndex < vertexCount; vertexIndex++) {
        const uint8_t* source = vtx + (size_t)vertexIndex * stride;
        GpuVertex& vertex = mesh.vertices[vertexIndex];
        memcpy(vertex.position, source, 12);
        float packedDirs[3];
        memcpy(packedDirs, source + 12, 12);
        if (packedFloats) {
            unpack_dir(packedDirs[0], vertex.normal);
            unpack_dir(packedDirs[1], vertex.tangent);
            unpack_dir(packedDirs[2], vertex.binormal);
        } else
            for (int vectorIndex = 0; vectorIndex < 3; vectorIndex++) {  // 0.47: three BGRA8 vectors (z, y, x, w bytes)
                float* out = vectorIndex == 0 ? vertex.normal : vectorIndex == 1 ? vertex.tangent : vertex.binormal;
                const uint8_t* packed = source + 12 + 4 * vectorIndex;
                float decoded[3] = {packed[2] / 127.5f - 1, packed[1] / 127.5f - 1, packed[0] / 127.5f - 1},
                      length = sqrtf(decoded[0] * decoded[0] + decoded[1] * decoded[1] + decoded[2] * decoded[2]);
                for (int axis = 0; axis < 3; axis++)
                    out[axis] = length > 1e-6f ? decoded[axis] / length : 0;
            }
        uint16_t halves[2];
        memcpy(halves, source + 24, 4);
        vertex.uv[0] = PackedVector::XMConvertHalfToFloat(halves[0]);
        vertex.uv[1] = PackedVector::XMConvertHalfToFloat(halves[1]);
        vertex.color = 0;  // blend weight = colour byte 0
        if (stride >= 32 && vertexBlend)
            memcpy(&vertex.color, source + 28, 4);
    }
    mesh.indices.resize(indexCount);
    for (uint32_t indexNumber = 0; indexNumber < indexCount; indexNumber++) {
        uint32_t vertexIndex = mesh.indexSize == 2 ? *(const uint16_t*)(mesh.indexData + 2 * indexNumber)
                                                   : *(const uint32_t*)(mesh.indexData + 4 * indexNumber);
        if (vertexIndex >= vertexCount)
            return false;
        mesh.indices[indexNumber] = vertexIndex;
    }
    return true;
}

// Positions and indices are also kept for picking.
void add_surface(const Renderer& renderer, Model& model, const MeshData& mesh, Material* mat) {
    // Offset by the vertices the model already had.
    uint32_t base = (uint32_t)model.positions.size();
    for (const GpuVertex& vertex : mesh.vertices) {
        model.positions.push_back({vertex.position[0], vertex.position[1], vertex.position[2]});
        model.bmin = {std::min(model.bmin.x, vertex.position[0]), std::min(model.bmin.y, vertex.position[1]),
                      std::min(model.bmin.z, vertex.position[2])};
        model.bmax = {std::max(model.bmax.x, vertex.position[0]), std::max(model.bmax.y, vertex.position[1]),
                      std::max(model.bmax.z, vertex.position[2])};
    }
    for (uint32_t vertexIndex : mesh.indices)
        model.indices.push_back(base + vertexIndex);
    uint32_t vertexCount = (uint32_t)mesh.vertices.size();
    uint32_t indexCount = (uint32_t)mesh.indices.size();
    Surface surface;
    surface.mat = mat;
    surface.indexCount = indexCount;
    surface.indexFormat = mesh.indexSize == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    D3D11_BUFFER_DESC bufferDesc{
        (UINT)(vertexCount * sizeof(GpuVertex)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA data{mesh.vertices.data(), 0, 0};
    renderer.dev->CreateBuffer(&bufferDesc, &data, &surface.vertexBuffer);
    bufferDesc = {indexCount * mesh.indexSize, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    data.pSysMem = mesh.indexData;
    renderer.dev->CreateBuffer(&bufferDesc, &data, &surface.indexBuffer);
    model.surfaces.push_back(surface);
}
// False when unreadable.
static bool load_surface(Renderer& renderer, Model& model, const std::vector<uint8_t>& bytes, Material* mat) {
    MeshData mesh;
    if (!decode_mesh(bytes, mat->vblend, mesh))
        return false;
    add_surface(renderer, model, mesh, mat);
    return true;
}

// The surfaces of a model's most detailed LOD, from its settings file: LOD 0, else the material list, else a lower LOD
// (a far proxy has only LOD 2).
std::vector<std::string> lod_surfaces(const bc::Node& settings) {
    std::vector<std::string> surfaces;
    if (const bc::Node* lodList = settings.get("lod_hierrarchy.LOD0.surfaces"))
        for (auto& entry : lodList->kids)
            surfaces.push_back(entry.text());
    if (surfaces.empty())
        if (const bc::Node* materialSettings = settings.child("material_settings"))
            for (auto& entry : materialSettings->kids)
                if (entry.name.rfind("lod", 0) != 0)
                    surfaces.push_back(entry.name);
    for (const char* lower : {"lod_hierrarchy.LOD1.surfaces", "lod_hierrarchy.LOD2.surfaces"})
        if (surfaces.empty())
            if (const bc::Node* lodList = settings.get(lower))
                for (auto& entry : lodList->kids)
                    surfaces.push_back(entry.text());
    return surfaces;
}

// The surfaces of each LOD of a model, most detailed first (lod_hierrarchy's LOD0, LOD1, ...); a model without LODs
// has one: lod_surfaces'.
std::vector<std::vector<std::string>> lod_lists(const bc::Node& settings) {
    std::vector<std::vector<std::string>> lods;
    for (int lod = 0;; lod++) {
        const bc::Node* lodList = settings.get("lod_hierrarchy.LOD" + std::to_string(lod) + ".surfaces");
        if (!lodList)
            break;
        lods.emplace_back();
        for (auto& entry : lodList->kids)
            lods.back().push_back(entry.text());
    }
    if (lods.empty())
        lods.push_back(lod_surfaces(settings));
    return lods;
}

// What a model is made of, from its settings file: the surfaces of a LOD (-1: its most detailed one, lod_surfaces)
// and their materials (none when the file is missing or unreadable, or it has no such LOD).
ModelParts model_parts(const Vfs& vfs, const std::string& name, int lod) {
    ModelParts parts;
    parts.folder = "models/" + name + ".model/";
    std::vector<uint8_t> bytes;
    if (vfs.read(parts.folder + "settings", bytes)) {
        try {
            bc::Node settings = bc::load(bytes);
            std::vector<std::string> surfaces;
            if (lod < 0)
                surfaces = lod_surfaces(settings);
            else if (std::vector<std::vector<std::string>> lods = lod_lists(settings); lod < (int)lods.size())
                surfaces = lods[lod];
            for (auto& surfaceName : surfaces) {
                std::string materialName;
                if (bc::Node* nameNode = settings.get("material_settings." + surfaceName + ".material_name"))
                    materialName = nameNode->text();
                parts.surfaces.push_back({surfaceName, materialName});
            }
        } catch (...) {
        }
    }
    return parts;
}
void load_model_part(Vfs& vfs, Renderer& renderer, Model& loaded, const ModelParts& parts, size_t part) {
    const auto& [surfaceName, materialName] = parts.surfaces[part];
    std::vector<uint8_t> meshBytes;
    if (vfs.read(parts.folder + "render/" + surfaceName + "/converted_model", meshBytes))
        load_surface(renderer, loaded, meshBytes,
                     materialName.empty() ? &renderer.defaultMat : material(vfs, renderer, materialName));
}
// By the model's files, without loading it.
CollisionKinds model_collision_kinds(const Vfs& vfs, const std::string& name) {
    std::string folder = "models/" + name + ".model/";
    return {vfs.exists(folder + "collision/vertices"), vfs.exists(folder + "walker_collision/exported_primitives") ||
                                                           vfs.exists(folder + "walker_collision/vertices")};
}
// Completes a model whose parts are loaded: its collision flags, and small bounds when it has nothing to draw.
void finish_model(const Vfs& vfs, Model& loaded, const ModelParts& parts) {
    std::string name = parts.folder.substr(7, parts.folder.size() - 14);  // the folder is "models/<name>.model/"
    CollisionKinds kinds = model_collision_kinds(vfs, name);
    loaded.collision = kinds.collision;
    loaded.walker = kinds.walker;
    if (loaded.surfaces.empty()) {
        loaded.bmin = {-0.25f, 0, -0.25f};
        loaded.bmax = {0.25f, 0.5f, 0.25f};
    }
}

// Cached: the surfaces of its most detailed LOD, its bounds and collision flags.
Model* model(Vfs& vfs, Renderer& renderer, const std::string& name) {
    auto it = renderer.models.find(name);
    if (it != renderer.models.end())
        return it->second.get();
    auto newModel = std::make_unique<Model>();
    ModelParts parts = model_parts(vfs, name);
    for (size_t part = 0; part < parts.surfaces.size(); part++)
        load_model_part(vfs, renderer, *newModel, parts, part);
    finish_model(vfs, *newModel, parts);
    return (renderer.models[name] = std::move(newModel)).get();
}

void release_model(Model& loaded) {
    for (auto& surface : loaded.surfaces) {
        release(surface.vertexBuffer);
        release(surface.indexBuffer);
    }
}

void release_assets(Renderer& renderer) {
    for (auto& [key, loaded] : renderer.models)
        release_model(*loaded);
    renderer.models.clear();
    renderer.materials.clear();
    for (auto& [key, texture] : renderer.textures)
        release(texture);
    renderer.textures.clear();
}

static void swap_caches(Renderer& renderer, AssetCaches& caches) {
    std::swap(caches.models, renderer.models);
    std::swap(caches.materials, renderer.materials);
    std::swap(caches.textures, renderer.textures);
}
// Textures at most maxTextureSize while the caches are in use.
UseCaches::UseCaches(Renderer& owner, AssetCaches& used, int maxTextureSize) : renderer(owner), caches(used) {
    swap_caches(renderer, caches);
    savedMaxTextureSize = renderer.maxTextureSize;
    renderer.maxTextureSize = maxTextureSize;
}
UseCaches::~UseCaches() {
    swap_caches(renderer, caches);
    renderer.maxTextureSize = savedMaxTextureSize;
}
void release_caches(Renderer& renderer, AssetCaches& caches) {
    UseCaches use(renderer, caches, renderer.maxTextureSize);
    release_assets(renderer);
}
