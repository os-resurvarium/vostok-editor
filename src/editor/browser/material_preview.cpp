#include "browser/material_preview.h"
#include "render/materials.h"
#include "render/renderer.h"

static const float kSphereRadius = 0.5f;
static const int kAround = 48;
static const int kPoleToPole = 24;
static const float kCubeHalf = 0.45f;
static const float kPlaneHalf = 1;
static const float kPlaneRepeats = 2;

// tangent: the direction of growing u; the binormal is made from it.
static void add_vertex(MeshData& mesh, XMFLOAT3 position, XMFLOAT3 normal, XMFLOAT3 tangent, float u, float v) {
    GpuVertex vertex{};
    XMFLOAT3 binormal;
    XMStoreFloat3(&binormal, XMVector3Cross(XMLoadFloat3(&normal), XMLoadFloat3(&tangent)));
    const XMFLOAT3* parts[4] = {&position, &normal, &tangent, &binormal};
    float* fields[4] = {vertex.position, vertex.normal, vertex.tangent, vertex.binormal};
    for (int part = 0; part < 4; part++) {
        fields[part][0] = parts[part]->x;
        fields[part][1] = parts[part]->y;
        fields[part][2] = parts[part]->z;
    }
    vertex.uv[0] = u;
    vertex.uv[1] = v;
    vertex.color = 0xFFFFFFFFu;
    mesh.vertices.push_back(vertex);
}
// Corners first, first + 1, first + 2, first + 3 around the quad.
static void add_quad(MeshData& mesh, uint32_t first) {
    for (uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
        mesh.indices.push_back(first + corner);
}
// u runs twice around, so the texels are about as wide as they are high.
static void sphere_mesh(MeshData& mesh) {
    for (int ring = 0; ring <= kPoleToPole; ring++) {
        float polar = XM_PI * ring / kPoleToPole;
        for (int step = 0; step <= kAround; step++) {
            float around = XM_2PI * step / kAround;
            XMFLOAT3 normal{sinf(polar) * cosf(around), cosf(polar), sinf(polar) * sinf(around)};
            XMFLOAT3 position{normal.x * kSphereRadius, normal.y * kSphereRadius, normal.z * kSphereRadius};
            add_vertex(mesh, position, normal, {-sinf(around), 0, cosf(around)}, 2.f * step / kAround,
                       (float)ring / kPoleToPole);
        }
    }
    uint32_t row = kAround + 1;
    for (uint32_t ring = 0; ring < (uint32_t)kPoleToPole; ring++)
        for (uint32_t step = 0; step < (uint32_t)kAround; step++) {
            uint32_t corner = ring * row + step;
            for (uint32_t index : {corner, corner + 1, corner + row + 1, corner, corner + row + 1, corner + row})
                mesh.indices.push_back(index);
        }
}
// Each face has its own four vertices with the whole texture on it.
static void cube_mesh(MeshData& mesh) {
    const XMFLOAT3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const XMFLOAT3 tangents[6] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
    for (int face = 0; face < 6; face++) {
        XMVECTOR normal = XMLoadFloat3(&normals[face]);
        XMVECTOR tangent = XMLoadFloat3(&tangents[face]);
        XMVECTOR down = XMVector3Cross(normal, tangent);
        uint32_t first = (uint32_t)mesh.vertices.size();
        const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        for (const float* corner : corners) {
            XMFLOAT3 position;
            XMStoreFloat3(&position, (normal + tangent * (corner[0] * 2 - 1) + down * (corner[1] * 2 - 1)) * kCubeHalf);
            add_vertex(mesh, position, normals[face], tangents[face], corner[0], corner[1]);
        }
        add_quad(mesh, first);
    }
}
static void plane_mesh(MeshData& mesh) {
    const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (const float* corner : corners)
        add_vertex(mesh, {corner[0] * kPlaneHalf, 0, corner[1] * kPlaneHalf}, {0, 1, 0}, {1, 0, 0},
                   (corner[0] + 1) / 2 * kPlaneRepeats, (corner[1] + 1) / 2 * kPlaneRepeats);
    add_quad(mesh, 0);
}

// In the vertex layout the model shaders read; 32-bit indices (indexData points at them).
MeshData shape_mesh(MaterialShape shape) {
    MeshData mesh;
    if (shape == MS_SPHERE)
        sphere_mesh(mesh);
    else if (shape == MS_CUBE)
        cube_mesh(mesh);
    else
        plane_mesh(mesh);
    mesh.indexSize = 4;
    mesh.indexData = (const uint8_t*)mesh.indices.data();
    return mesh;
}
const char* shape_word(MaterialShape shape) {
    static const char* const kWords[MS_SHAPE_COUNT] = {"sphere", "cube", "plane"};
    return kWords[shape];
}

// The plane is seen from higher up: from the usual low angle it is a sliver.
void frame_shape(Orbit& orbit, const Model& model, MaterialShape shape) {
    static const float kPlanePitch = 0.9f;
    orbit_frame(orbit, model.bmin, model.bmax);
    if (shape == MS_PLANE)
        orbit.pitch = kPlanePitch;
}

// Loads into the preview's own caches (textures at most kPreviewTextureSize). Nothing happens when that material
// is already shown on that shape.
void material_preview_show(Vfs& vfs, Renderer& renderer, ModelPreview& preview, const std::string& material,
                           MaterialShape shape) {
    std::string key = "material:" + material + "#" + shape_word(shape);
    if (preview.name == key)
        return;
    preview_show(renderer, preview, key, -1);
    UseCaches use(renderer, preview.caches, kPreviewTextureSize);
    MeshData mesh = shape_mesh(shape);
    mesh.indexData = (const uint8_t*)mesh.indices.data();  // the copy's own indices
    add_surface(renderer, preview.model, mesh, ::material(vfs, renderer, material));
    preview.partsRead = true;
    preview.loaded = true;
}
