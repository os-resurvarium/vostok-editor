#include "browser/model_preview.h"
#include "render/renderer.h"
#include "render/scene.h"

// The wire tint is mixed fully into the surface colour.
static const XMFLOAT4 kWireTint{0.75f, 0.85f, 1.f, 1.f};
static const uint32_t kBoundsColour = 0xFF40D0FFu;  // RGBA8: amber
static const uint32_t kHumanColour = 0xFFFFFFFFu;
static const uint32_t kCollisionAlpha = 0x70u;

// Frees what the preview had loaded; the new one loads in preview_load.
void preview_show(Renderer& renderer, ModelPreview& preview, const std::string& name, int lod) {
    if (preview.name == name && preview.lod == lod)
        return;
    release_model(preview.model);
    release_caches(renderer, preview.caches);
    preview.model = Model{};
    preview.parts = ModelParts{};
    preview.partsRead = false;
    preview.loaded = false;
    preview.nextPart = 0;
    if (preview.collisionFor != name) {
        release(preview.collision);
        preview.collisionVertices = 0;
        preview.collisionFor.clear();
    }
    preview.name = name;
    preview.lod = lod;
    preview.drawn.clear();
}

// Into the preview's own caches (textures at most kPreviewTextureSize); true when all are loaded.
bool preview_load(Vfs& vfs, Renderer& renderer, ModelPreview& preview, Deadline deadline) {
    if (preview.loaded || preview.name.empty())
        return preview.loaded;
    auto started = std::chrono::steady_clock::now();
    if (!preview.partsRead) {
        preview.parts = model_parts(vfs, preview.name, preview.lod);
        preview.partsRead = true;
    }
    {
        UseCaches use(renderer, preview.caches, kPreviewTextureSize);
        while (preview.nextPart < preview.parts.surfaces.size() && !past(deadline))
            load_model_part(vfs, renderer, preview.model, preview.parts, preview.nextPart++);
    }
    if (preview.nextPart == preview.parts.surfaces.size()) {
        finish_model(vfs, preview.model, preview.parts);
        preview.loaded = true;
    }
    double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstLoadMs = std::max(preview.worstLoadMs, milliseconds);
    return preview.loaded;
}

// Once per model: each triangle in its face's colour.
void preview_set_collision(Renderer& renderer, ModelPreview& preview, const CollisionMesh& mesh,
                           const std::vector<uint32_t>& faceColours) {
    if (preview.collisionFor == preview.name || mesh.indices.empty())
        return;
    std::vector<LineV> vertices;
    vertices.reserve(mesh.indices.size());
    for (size_t corner = 0; corner < mesh.indices.size(); corner++) {
        uint16_t face = mesh.faces[corner / 3];
        uint32_t colour = face < faceColours.size() ? faceColours[face] : 0xFFFFFFFFu;
        vertices.push_back({mesh.positions[mesh.indices[corner]], (colour & 0x00FFFFFFu) | kCollisionAlpha << 24});
    }
    D3D11_BUFFER_DESC desc{
        (UINT)(vertices.size() * sizeof(LineV)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
    release(preview.collision);
    renderer.dev->CreateBuffer(&desc, &data, &preview.collision);
    preview.collisionVertices = (UINT)vertices.size();
    preview.collisionFor = preview.name;
    preview.drawn.clear();
}

// Lines, both sides, pulled a little toward the camera.
static ID3D11RasterizerState* wire_state(Renderer& renderer, ModelPreview& preview) {
    if (!preview.wireState) {
        D3D11_RASTERIZER_DESC desc{};
        desc.FillMode = D3D11_FILL_WIREFRAME;
        desc.CullMode = D3D11_CULL_NONE;
        desc.DepthBias = -16;
        desc.SlopeScaledDepthBias = -1;
        desc.DepthClipEnable = TRUE;
        renderer.dev->CreateRasterizerState(&desc, &preview.wireState);
    }
    return preview.wireState;
}

// Everything the picture shows, as text: the picture is redrawn only when it changes.
static std::string draw_state(const ModelPreview& preview, const Orbit& orbit, const PreviewOptions& options,
                              const PreviewLight& light, int size) {
    char text[400];
    snprintf(text, sizeof text, "%s|%d|%zu|%d|%g %g %g %g %g %g|%d%d%d%d|%d|%d|%g %g %g %g %g %g %g %g %g %g",
             preview.name.c_str(), preview.lod, preview.nextPart, preview.collisionVertices > 0, orbit.yaw, orbit.pitch,
             orbit.distance, orbit.target.x, orbit.target.y, orbit.target.z, options.wireframe, options.collision,
             options.bounds, options.human, (int)options.background, size, light.exposure, light.sun.x, light.sun.y,
             light.sun.z, light.sunColor.x, light.sunColor.y, light.sunColor.z, light.background[0],
             light.background[1], light.background[2]);
    return text;
}

// Beside the model's left side (lowest x), on its floor, half way along z.
static XMFLOAT3 human_feet(const Model& model) {
    return {model.bmin.x - 0.8f, model.bmin.y, (model.bmin.z + model.bmax.z) / 2};
}
// The camera frames both the model and the figure when the figure is on.
void human_bounds(const Model& model, XMFLOAT3& low, XMFLOAT3& high) {
    XMFLOAT3 feet = human_feet(model);
    low = {std::min(model.bmin.x, feet.x - 0.3f), model.bmin.y, std::min(model.bmin.z, feet.z - 0.3f)};
    high = {model.bmax.x, std::max(model.bmax.y, feet.y + kHumanHeight), std::max(model.bmax.z, feet.z + 0.3f)};
}
// A 1.8 m stick figure facing the camera; side: the camera's right.
static void human_lines(Renderer& renderer, XMFLOAT3 feet, XMVECTOR side) {
    XMVECTOR base = XMLoadFloat3(&feet);
    XMVECTOR up = XMVectorSet(0, 1, 0, 0);
    auto at = [&](float across, float height) {
        XMFLOAT3 point;
        XMStoreFloat3(&point, base + side * across + up * height);
        return point;
    };
    const float segments[][4] = {{0, 1.56f, 0, 0.95f},
                                 {-0.22f, 1.45f, 0.22f, 1.45f},
                                 {-0.22f, 1.45f, -0.27f, 0.82f},
                                 {0.22f, 1.45f, 0.27f, 0.82f},
                                 {0, 0.95f, -0.14f, 0},
                                 {0, 0.95f, 0.14f, 0},
                                 {-0.3f, kHumanHeight, 0.3f, kHumanHeight}};
    for (const float* segment : segments)
        line(renderer, at(segment[0], segment[1]), at(segment[2], segment[3]), kHumanColour);
    for (int step = 0; step < 12; step++) {  // the head
        float from = step * XM_2PI / 12, to = (step + 1) * XM_2PI / 12;
        line(renderer, at(0.11f * sinf(from), 1.68f + 0.12f * cosf(from)),
             at(0.11f * sinf(to), 1.68f + 0.12f * cosf(to)), kHumanColour);
    }
}

// The frame constants must be set.
static void draw_contents(Renderer& renderer, ModelPreview& preview, const Orbit& orbit, const PreviewOptions& options,
                          const PreviewLight& light) {
    XMMATRIX world = XMMatrixIdentity();
    bind_mesh_pipeline(renderer, false);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    draw_model(renderer, preview.model, world, light.sh, {0, 0, 0, 0}, false, 0, false);
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    draw_model(renderer, preview.model, world, light.sh, {0, 0, 0, 0}, false, 1, false);
    draw_model(renderer, preview.model, world, light.sh, {0, 0, 0, 0}, false, 2, false);
    if (options.wireframe) {
        renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        for (int pass = 0; pass < 3; pass++)
            draw_model(renderer, preview.model, world, light.sh, kWireTint, false, pass, false, nullptr,
                       wire_state(renderer, preview));
    }
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    if (options.collision && preview.collision)
        draw_vertices(renderer, preview.collision, preview.collisionVertices, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                      renderer.rsDecal);
    renderer.lines.clear();
    if (options.bounds && preview.loaded)
        box_lines(renderer, world, preview.model.bmin, preview.model.bmax, kBoundsColour);
    if (options.human && preview.loaded)
        human_lines(renderer, human_feet(preview.model), XMVectorSet(cosf(orbit.yaw), 0, sinf(orbit.yaw), 0));
    draw_lines(renderer);
    renderer.lines.clear();
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// Draws only when what it shows changed.
ID3D11ShaderResourceView* preview_draw(Renderer& renderer, ModelPreview& preview, const Orbit& orbit,
                                       const PreviewOptions& options, const PreviewLight& light, int size) {
    preview_target_make(renderer, preview.target, size);
    std::string state = draw_state(preview, orbit, options, light, size);
    if (state == preview.drawn)
        return preview.target.srv;
    auto started = std::chrono::steady_clock::now();
    renderer.ctx->OMSetRenderTargets(1, &preview.target.rtv, preview.target.dsv);
    renderer.ctx->ClearRenderTargetView(preview.target.rtv, light.background);
    renderer.ctx->ClearDepthStencilView(preview.target.dsv, D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, (float)size, (float)size, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    XMFLOAT4X4 viewProjection;
    XMStoreFloat4x4(&viewProjection, orbit_view_projection(orbit));
    XMFLOAT3 editorCamera = renderer.cam.pos;
    renderer.cam.pos = orbit_eye(orbit);  // set_frame gives the shaders the camera's place (highlights)
    bool sunOn = light.sunColor.x + light.sunColor.y + light.sunColor.z > 0;
    set_frame(renderer, viewProjection, light.exposure, light.sun, sunOn ? 1.f : 0.f, light.sunColor, {0, 0, 0, 0},
              false);
    renderer.cam.pos = editorCamera;
    draw_contents(renderer, preview, orbit, options, light);
    preview.drawn = state;
    preview.drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstDrawMs = std::max(preview.worstDrawMs, preview.drawMs);
    return preview.target.srv;
}

// A warm sun from the front left and a soft sky from above.
PreviewLight studio_light(PreviewBackground background) {
    PreviewLight light;
    XMStoreFloat3(&light.sun, XMVector3Normalize(XMVectorSet(-0.5f, 0.8f, -0.6f, 0)));
    light.sunColor = {1.6f, 1.55f, 1.45f};
    light.sh[0] = {0.6f / 0.282095f, 0.62f / 0.282095f, 0.68f / 0.282095f, 0};
    light.sh[1] = {-0.25f, -0.25f, -0.3f, 0};
    const float grey[4] = {0.025f, 0.028f, 0.035f, 1}, sky[4] = {0.22f, 0.36f, 0.58f, 1};
    memcpy(light.background, background == PB_SKY ? sky : grey, sizeof light.background);
    return light;
}

void preview_release(Renderer& renderer, ModelPreview& preview) {
    release_model(preview.model);
    release_caches(renderer, preview.caches);
    release(preview.collision);
    release(preview.wireState);
    preview_target_release(preview.target);
    preview = ModelPreview{};
}
