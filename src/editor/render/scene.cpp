// The scene renderer: lines, the mesh pipeline, model previews, the sun, shadows and the whole scene pass.
#include "render/scene.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/anomalies.h"
#include "game/decals.h"
#include "game/sounds.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/visibility.h"
#include "render/atmosphere.h"
#include "render/decals.h"
#include "render/device.h"
#include "render/gameview.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/textures.h"
#include "tools/decal_handles.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/terrain_sculpt.h"
#include "tools/viewport.h"

// Packs a colour and an alpha (0-1) into RGBA8.
uint32_t rgba(XMFLOAT3 color, float alpha) {
    auto toByte = [](float value) {
        return (uint32_t)std::clamp(value * 255.f + 0.5f, 0.f, 255.f);
    };
    return toByte(color.x) | toByte(color.y) << 8 | toByte(color.z) << 16 | toByte(alpha) << 24;
}
void line(Renderer& renderer, XMFLOAT3 from, XMFLOAT3 to, uint32_t color) {
    renderer.lines.push_back({from, color});
    renderer.lines.push_back({to, color});
}
void box_lines(Renderer& renderer, FXMMATRIX transform, XMFLOAT3 boundsMin, XMFLOAT3 boundsMax, uint32_t color) {
    XMFLOAT3 corners[8];
    for (int corner = 0; corner < 8; corner++) {
        XMVECTOR point = XMVectorSet(corner & 1 ? boundsMax.x : boundsMin.x, corner & 2 ? boundsMax.y : boundsMin.y,
                                     corner & 4 ? boundsMax.z : boundsMin.z, 1);
        XMStoreFloat3(&corners[corner], XMVector3TransformCoord(point, transform));
    }
    int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& edge : edges)
        line(renderer, corners[edge[0]], corners[edge[1]], color);
}

// The mean ambient brightness of the probes (luminance of their SH band 0, radiance units).
float avg_ambient(const Project& project) {
    double sum = 0;
    int count = 0;
    for (auto& probe : project.probes) {
        sum += (0.3 * probe.sh[0].x + 0.59 * probe.sh[0].y + 0.11 * probe.sh[0].z) * 0.282095;
        count++;
    }
    return count && sum > 0 ? (float)(sum / count) : 1.f;  // no probe light: unit ambient (auto exposure follows)
}

void set_frame(const Renderer& renderer, const XMFLOAT4X4& vp, float ev_mul, XMFLOAT3 sun, float sunOn, XMFLOAT3 sunCol,
               XMFLOAT4 fog, bool shadows) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.cbFrame, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    FrameCB* frame = (FrameCB*)mapped.pData;
    XMStoreFloat4x4(&frame->viewProj, XMMatrixTranspose(XMLoadFloat4x4(&vp)));
    XMStoreFloat4x4(&frame->shadowVP, XMMatrixTranspose(XMLoadFloat4x4(&renderer.shadowVP)));
    XMStoreFloat4x4(&frame->shadowVP2, XMMatrixTranspose(XMLoadFloat4x4(&renderer.shadowVP2)));
    XMStoreFloat4x4(&frame->invViewProj, XMMatrixTranspose(XMMatrixInverse(nullptr, XMLoadFloat4x4(&vp))));
    frame->skyTop = renderer.skyTop;
    frame->fogParams = renderer.fogParams;
    frame->apA = renderer.apA;
    frame->apB = renderer.apB;
    frame->apC = renderer.apC;
    frame->apD = renderer.apD;
    frame->apE = renderer.apE;
    frame->apF = renderer.apF;
    frame->apG = renderer.apG;
    frame->probeGrid = renderer.probeGrid;
    memcpy(frame->probeGridSize, renderer.probeGridSize, sizeof frame->probeGridSize);
    frame->sunDir = {sun.x, sun.y, sun.z, sunOn};
    frame->sunColor = {sunCol.x, sunCol.y, sunCol.z, 0};
    frame->fogColor = fog;
    frame->camPos = {renderer.cam.pos.x, renderer.cam.pos.y, renderer.cam.pos.z, ev_mul};
    frame->opts = {renderer.view.normals ? 1.f : 0.f, renderer.view.shadows && shadows ? 1.f : 0.f,
                   renderer.view.flipBlend ? 1.f : 0.f,
                   renderer.view.debug   ? 2.f
                   : renderer.view.unlit ? 1.f
                                         : 0.f};
    renderer.ctx->Unmap(renderer.cbFrame, 0);
}

// Lighting check: green = inside its probe's box, yellow = near one, red = no probe covers it
static XMFLOAT4 coverage_tint(float score) {
    if (score <= 1.f)
        return {0.1f, 0.9f, 0.2f, 0.45f};
    if (score <= 2.f)
        return {1.f, 0.85f, 0.1f, 0.5f};
    return {1.f, 0.1f, 0.1f, 0.6f};
}

// shadow: the shadow casters' pixel shader.
void bind_mesh_pipeline(const Renderer& renderer, bool shadow) {
    renderer.ctx->IASetInputLayout(renderer.layout);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->VSSetShader(renderer.vs, nullptr, 0);
    renderer.ctx->PSSetShader(shadow ? renderer.shadowPs : renderer.ps, nullptr, 0);
    ID3D11Buffer* cbs[2] = {renderer.cbFrame, renderer.cbObject};
    renderer.ctx->VSSetConstantBuffers(0, 2, cbs);
    renderer.ctx->PSSetConstantBuffers(0, 2, cbs);
    ID3D11SamplerState* samplers[2] = {renderer.sWrap, renderer.sCmp};
    renderer.ctx->PSSetSamplers(0, 2, samplers);
}

// Draws the surfaces of a model that belong to the pass (0 opaque, 1 decal, 2 transparent) with its ambient light
// (sh: SH9) and tint; probeLight: the game lighting's probes light it; shadow: as a shadow caster; rasterizer: a state
// for every surface (null: by material).
void draw_model(const Renderer& renderer, const Model& model, FXMMATRIX world, const XMFLOAT4* sh, XMFLOAT4 tint,
                bool mirrored, int pass, bool shadow, bool probeLight, ID3D11RasterizerState* rasterizer) {
    ObjectCB constants;
    XMStoreFloat4x4(&constants.world, XMMatrixTranspose(world));
    for (int coefficient = 0; coefficient < 9; coefficient++)
        constants.sh[coefficient] = sh[coefficient];
    constants.tint = tint;
    for (auto& surface : model.surfaces) {
        Material* mat = surface.mat;
        if (mat->pass != pass || (shadow && !mat->castShadow))
            continue;
        if (renderer.waterPass ? !mat->water : (renderer.heightPass && mat->alphaRef >= 0))
            continue;  // water surfaces / no leaves or grass
        bool layered = mat->layered && mat->mask;
        bool terrain = mat->terrain && mat->mask;
        bool terrainNormals = terrain && std::any_of(std::begin(mat->layerNormal), std::end(mat->layerNormal),
                                                     [](ID3D11ShaderResourceView* map) { return map != nullptr; });
        constants.mat = {mat->alphaRef, mat->vblend ? 1.f : 0.f, mat->normal || terrainNormals ? 1.f : 0.f,
                         mat->multiply ? 2.f
                         : mat->pass   ? 1.f
                                       : 0.f};
        constants.albedoColor = mat->color;
        constants.mat2 = {mat->trans ? 1.f : 0.f, terrain && mat->layer[4] ? 1.f : 0.f, 0, 0};
        constants.surface = mat->surface;
        constants.layerTile = {mat->layerTile[0], mat->layerTile[1], mat->layerTile[2], mat->layerTile[3]};
        constants.layerTile2 = {mat->layerTile[4], mat->maskTile, layered ? 1.f : 0.f, terrain ? 1.f : 0.f};
        for (int layerIndex = 0; layerIndex < 5; layerIndex++)
            constants.layerColor[layerIndex] = mat->layerColor[layerIndex];
        if (terrainNormals) {
            ID3D11ShaderResourceView* normals[4];
            for (int layerIndex = 0; layerIndex < 4; layerIndex++)
                normals[layerIndex] = mat->layerNormal[layerIndex] ? mat->layerNormal[layerIndex] : renderer.flatNormal;
            renderer.ctx->PSSetShaderResources(19, 4, normals);
        }
        if (layered || terrain) {
            ID3D11ShaderResourceView* layers[6] = {mat->mask,
                                                   mat->layer[0] ? mat->layer[0] : renderer.white,
                                                   mat->layer[1] ? mat->layer[1] : renderer.white,
                                                   mat->layer[2] ? mat->layer[2] : renderer.white,
                                                   mat->layer[3] ? mat->layer[3] : renderer.white,
                                                   mat->layer[4] ? mat->layer[4] : renderer.white};
            renderer.ctx->PSSetShaderResources(9, 6, layers);
        }
        constants.lighting = {probeLight && renderer.gameLighting ? 1.f : 0.f, 0, 0, 0};
        if (pass == 1)
            renderer.ctx->OMSetBlendState(mat->multiply ? renderer.bsMul : renderer.bsAlpha, nullptr, 0xffffffff);
        D3D11_MAPPED_SUBRESOURCE mapped;
        renderer.ctx->Map(renderer.cbObject, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
        memcpy(mapped.pData, &constants, sizeof constants);
        renderer.ctx->Unmap(renderer.cbObject, 0);
        ID3D11ShaderResourceView* textures[3] = {mat->albedo ? mat->albedo : renderer.white,
                                                 mat->blend ? mat->blend : renderer.white,
                                                 mat->normal ? mat->normal : renderer.flatNormal};
        renderer.ctx->PSSetShaderResources(0, 3, textures);
        if (mat->trans)
            renderer.ctx->PSSetShaderResources(5, 1, &mat->trans);
        if (renderer.gameLighting) {
            ID3D11ShaderResourceView* surfaceMaps[2] = {mat->smoothness ? mat->smoothness : renderer.white,
                                                        mat->metalness ? mat->metalness : renderer.white};
            renderer.ctx->PSSetShaderResources(15, 2, surfaceMaps);
        }
        renderer.ctx->RSSetState(
            rasterizer            ? rasterizer
            : renderer.heightPass ? renderer.rsNone
            : shadow    ? renderer.rsShadowNone /* casters both sides: single-sided planks / mirrored copies */
            : pass == 1 ? renderer.rsDecal
            : (mat->twoSided || pass == 2) ? renderer.rsNone
            : mirrored                     ? renderer.rsFront
                                           : renderer.rsBack);
        UINT stride = sizeof(GpuVertex), offset = 0;
        renderer.ctx->IASetVertexBuffers(0, 1, &surface.vertexBuffer, &stride, &offset);
        renderer.ctx->IASetIndexBuffer(surface.indexBuffer, surface.indexFormat, 0);
        renderer.ctx->DrawIndexed(surface.indexCount, 0, 0);
    }
}

// The ambient light (SH9) of objects without a probe: the probes' mean, or 0.47's sky and ground colours.
void ambient_without_probe(Project& project, XMFLOAT4 sh[9]) {
    for (int coefficient = 0; coefficient < 9; coefficient++)
        sh[coefficient] = {0, 0, 0, 0};
    float ambient = avg_ambient(project) / 0.282095f;
    sh[0] = {ambient, ambient, ambient, 0};
    float high[4], low[4];
    bc::Node* env = env_node(project);
    if (project.probes.empty() && getv(env, "height_based_ambient_high_color", high, 3) &&
        getv(env, "height_based_ambient_low_color", low, 3)) {
        float bandFactor = 0.75f / 0.488603f;  // 0.47: sky colour from above, ground colour from below
        sh[0] = {(high[0] + low[0]) * 0.5f / 0.282095f, (high[1] + low[1]) * 0.5f / 0.282095f,
                 (high[2] + low[2]) * 0.5f / 0.282095f, 0};
        sh[1] = {-(high[0] - low[0]) * 0.5f * bandFactor, -(high[1] - low[1]) * 0.5f * bandFactor,
                 -(high[2] - low[2]) * 0.5f * bandFactor, 0};
    }
}

// Draws the map's meshes (then the grass) of one pass, skipping those outside the frustum and tiny far ones. The
// opaque pass marks each pixel's surface kind in the stencil for the projected decals (render/decals.h).
void draw_instances(Editor& editor, Renderer& renderer, const BoundingFrustum* frustum, bool shadow, FXMVECTOR camPos,
                    int pass, bool grass) {
    bind_mesh_pipeline(renderer, shadow);
    XMFLOAT4 flat[9];
    ambient_without_probe(editor.project, flat);
    XMFLOAT4 dark[9] = {};  // probe bake, first pass
    ID3D11DepthStencilState* surfaceWrite = !shadow && pass == 0 ? surface_writing_state(renderer) : nullptr;
    for (auto& inst : editor.project.inst) {
        if (inst.list != L_VISUAL || !inst_shown(editor, inst) || !inst.model || inst.model->surfaces.empty())
            continue;
        if (renderer.heightPass && !renderer.waterPass && !inst.model->collision && !inst.model->walker)
            continue;
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMLoadFloat3(&inst.wmin), XMLoadFloat3(&inst.wmax));
        if (frustum && !frustum->Intersects(box))
            continue;
        static const char* only = getenv("VOSTOK_SHADOW_ONLY");  // debug: shadow casters filtered by model name
        if (shadow && only && inst.label.find(only) == std::string::npos)
            continue;
        if (!shadow) {  // skip tiny far objects
            float radius = XMVectorGetX(XMVector3Length(XMLoadFloat3(&box.Extents)));
            float distance = XMVectorGetX(XMVector3Length(XMLoadFloat3(&box.Center) - camPos));
            if (!renderer.top && radius / std::max(distance, 1.f) < 0.002f)
                continue;
        }
        bool selected = is_selected(editor, inst.list, inst.index);
        if (surfaceWrite)
            renderer.ctx->OMSetDepthStencilState(surfaceWrite, inst.surface);
        draw_model(renderer, *inst.model, XMLoadFloat4x4(&inst.world),
                   renderer.noAmbient ? dark
                   : inst.probe >= 0  ? editor.project.probes[inst.probe].sh
                                      : flat,
                   renderer.drawingGameView   ? XMFLOAT4{0, 0, 0, 0}
                   : selected                 ? XMFLOAT4{1.f, 0.6f, 0.1f, 0.35f}
                   : renderer.view.lightCheck ? coverage_tint(inst.probeScore)
                                              : XMFLOAT4{0, 0, 0, 0},
                   inst.mirrored, pass, shadow, !renderer.noAmbient);
    }
    if (!grass || !renderer.view.foliage || !editor.listShown[L_VISUAL] || renderer.heightPass)
        return;
    for (auto& inst : editor.project.grass) {  // grass: frustum, then the size rule (1 m tufts out to ~250 m)
        float distance = XMVectorGetX(XMVector3Length(XMLoadFloat3(&inst.pos) - camPos));
        if (shadow && distance > 200)
            continue;
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMLoadFloat3(&inst.wmin), XMLoadFloat3(&inst.wmax));
        if (frustum && !frustum->Intersects(box))
            continue;
        if (!shadow && !renderer.top &&
            XMVectorGetX(XMVector3Length(XMLoadFloat3(&box.Extents))) / std::max(distance, 1.f) < 0.002f)
            continue;
        if (surfaceWrite)
            renderer.ctx->OMSetDepthStencilState(surfaceWrite, SURFACE_FOLIAGE);
        draw_model(renderer, *inst.model, XMLoadFloat4x4(&inst.world),
                   renderer.noAmbient ? dark
                   : inst.probe >= 0  ? editor.project.probes[inst.probe].sh
                                      : flat,
                   XMFLOAT4{0, 0, 0, 0}, false, pass, shadow, !renderer.noAmbient);
    }
}

// Draws a model alone into a target (a square viewport at x, y), turned by the time t in seconds.
void render_model_into(const Renderer& renderer, const Model& model, float time, ID3D11RenderTargetView* rtv,
                       ID3D11DepthStencilView* dsv, float left, float top, float size, bool clear) {
    std::vector<PlacedModel> alone{{&model, {}}};
    XMStoreFloat4x4(&alone[0].world, XMMatrixIdentity());
    render_models_into(renderer, alone, time, rtv, dsv, left, top, size, clear);
}
static void placed_bounds(const std::vector<PlacedModel>& models, XMVECTOR& boundsMin, XMVECTOR& boundsMax) {
    boundsMin = XMVectorReplicate(1e30f);
    boundsMax = XMVectorReplicate(-1e30f);
    for (const PlacedModel& placed : models)
        for (int corner = 0; corner < 8; corner++) {
            XMVECTOR point = XMVectorSet(corner & 1 ? placed.model->bmax.x : placed.model->bmin.x,
                                         corner & 2 ? placed.model->bmax.y : placed.model->bmin.y,
                                         corner & 4 ? placed.model->bmax.z : placed.model->bmin.z, 1);
            point = XMVector3TransformCoord(point, XMLoadFloat4x4(&placed.world));
            boundsMin = XMVectorMin(boundsMin, point);
            boundsMax = XMVectorMax(boundsMax, point);
        }
}
// Draws models together into a target (a square viewport at x, y), framed by their bounds and turned about their
// centre by the time t in seconds (thumbnails, contact sheets).
void render_models_into(const Renderer& renderer, const std::vector<PlacedModel>& models, float time,
                        ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, float left, float top, float size,
                        bool clear) {
    XMVECTOR boundsMin, boundsMax;
    placed_bounds(models, boundsMin, boundsMax);
    XMVECTOR center = (boundsMin + boundsMax) * 0.5f;
    float radius = std::max(0.05f, XMVectorGetX(XMVector3Length(boundsMax - boundsMin)) * 0.5f),
          fov = XMConvertToRadians(40);
    float dist = radius / sinf(fov / 2) * 1.05f;
    XMMATRIX turn = XMMatrixTranslationFromVector(-center) * XMMatrixRotationY(time * 0.6f);
    XMMATRIX view = XMMatrixLookAtLH(XMVectorSet(0, dist * sinf(0.35f), -dist * cosf(0.35f), 1), XMVectorZero(),
                                     XMVectorSet(0, 1, 0, 0));
    XMFLOAT4X4 viewProj;
    XMStoreFloat4x4(&viewProj, view * XMMatrixPerspectiveFovLH(fov, 1, dist * 0.02f, dist * 3));
    float bg[4] = {0.025f, 0.028f, 0.035f, 1};  // linear: shows as dark grey
    renderer.ctx->OMSetRenderTargets(1, &rtv, dsv);
    if (clear)
        renderer.ctx->ClearRenderTargetView(rtv, bg);
    renderer.ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{left, top, size, size, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    XMFLOAT3 sun;
    XMStoreFloat3(&sun, XMVector3Normalize(XMVectorSet(-0.5f, 0.8f, -0.6f, 0)));
    set_frame(renderer, viewProj, 1.f, sun, 1, {1.6f, 1.55f, 1.45f}, {0, 0, 0, 0}, false);
    XMFLOAT4 sh[9] = {{0.6f / 0.282095f, 0.62f / 0.282095f, 0.68f / 0.282095f, 0},
                      {-0.25f, -0.25f, -0.3f, 0}};  // soft sky from above
    bind_mesh_pipeline(renderer, false);
    for (const PlacedModel& placed : models)
        draw_model(renderer, *placed.model, XMLoadFloat4x4(&placed.world) * turn, sh, {0, 0, 0, 0}, false, 0, false);
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    for (int pass = 1; pass <= 2; pass++)
        for (const PlacedModel& placed : models)
            draw_model(renderer, *placed.model, XMLoadFloat4x4(&placed.world) * turn, sh, {0, 0, 0, 0}, false, pass,
                       false);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// The direction toward the sun, from the environment's sun_elevation and sun_azimuth (plus the view's offset).
XMFLOAT3 sun_dir(Project& project, Renderer& renderer) {
    bc::Node* env = env_node(project);
    float elevation = XMConvertToRadians(getf(env, "sun_elevation", 60)),
          azimuth = XMConvertToRadians(getf(env, "sun_azimuth", 0) + renderer.view.azOffset);
    // The game's sunlight travels along (cos az cos el, -sin el, sin az cos el); this is the opposite, toward the sun.
    return {-cosf(elevation) * cosf(azimuth), sinf(elevation), -cosf(elevation) * sinf(azimuth)};
}

// The exposure factor: from the view's EV (with auto exposure the mid grey of the average ambient) or the game view's.
static float frame_exposure(Renderer& renderer, const bc::Node* env, float ambient) {
    float ev = renderer.view.ev;
    if (renderer.view.autoEv &&
        !renderer.gameLighting) {  // mid grey from the average ambient, clamped to the map's EV range
        ev = log2f(std::max(ambient, 1e-3f)) + 1.5f;
        if (env && env->child("min_auto_exposure_value") && env->child("max_auto_exposure_value"))
            ev = std::clamp(ev, getf(env, "min_auto_exposure_value", 6), getf(env, "max_auto_exposure_value", 14));
        renderer.view.ev = ev;
    }
    return renderer.gameLighting ? renderer.gvExposureMul : exp2f(-ev);
}

// The sun's colour: sun_tint (sun_color in 0.47), its hue for the shaders, then the light that reaches the ground.
static XMFLOAT3 sun_colour(Project& project, Renderer& renderer, const bc::Node* env, float ambient) {
    float sunIntensity = getf(env, "sun_intensity_r2", 1) * renderer.view.sunStrength *
                         ambient;  // shortcut: sun relative to the probe light, absolute scale unknown
    float sunTint[4] = {1, 1, 1, 1};
    if (!getv(env, "sun_tint", sunTint, 3))
        getv(env, "sun_color", sunTint, 3);  // 0.47: sun_color
    {
        float largest = std::max({sunTint[0], sunTint[1], sunTint[2], 1e-6f});
        renderer.apG = {sunTint[0] / largest, sunTint[1] / largest, sunTint[2] / largest, 0};
    }
    float sunTransmittance[3];
    if (renderer.gameLighting &&
        atm_sun_transmittance(project, renderer, renderer.cam.pos.y,
                              sunTransmittance)) {  // the game's own transmittance table (atmosphere.cpp)
        // sun_lighting.ps: T x cb5[0] x (144809.86, 129443.62, 127098.89); cb5[0] = sun_tint x sun_intensity_r2 / pi
        const float solar[3] = {144809.859375f, 129443.617188f, 127098.890625f};
        sunIntensity = getf(env, "sun_intensity_r2", 1) / XM_PI * renderer.gameSun;
        for (int channel = 0; channel < 3; channel++)
            sunTint[channel] *= sunTransmittance[channel] * solar[channel];
    } else if (renderer.gameLighting) {  // fallback: Preetham transmittance (Rayleigh + aerosol, air_turbidity)
        float zenithAngle = XMConvertToRadians(90 - std::clamp(getf(env, "sun_elevation", 45), 1.f, 90.f)),
              turbidity = getf(env, "air_turbidity", 2);
        float airMass = 1 / (cosf(zenithAngle) + 0.15f * powf(93.885f - XMConvertToDegrees(zenithAngle), -1.253f)),
              beta = 0.04608f * turbidity - 0.04586f;
        float wavelength[3] = {0.65f, 0.57f, 0.475f}, transmittance[3];
        for (int channel = 0; channel < 3; channel++)
            transmittance[channel] = expf(-0.008735f * powf(wavelength[channel], -4.08f) * airMass) *
                                     expf(-beta * powf(wavelength[channel], -1.3f) * airMass);
        float luminance = 0.2126f * transmittance[0] + 0.7152f * transmittance[1] + 0.0722f * transmittance[2];
        for (int channel = 0; channel < 3; channel++)
            sunTint[channel] *= transmittance[channel] / luminance;
    }
    return {sunIntensity * sunTint[0], sunIntensity * sunTint[1], sunIntensity * sunTint[2]};
}

// The fog's colour and density (and the fog parameters of the shaders).
static XMFLOAT4 fog_of(Renderer& renderer, const bc::Node* env, float ambient, float evMul) {
    float fogTint[4] = {0.7f, 0.75f, 0.8f, 1};
    if (!getv(env, "fog_tint", fogTint, 3))
        getv(env, "fog_color", fogTint, 3);
    float fogLum = ambient * evMul * 0.8f;
    // shortcut: density scale 0.0006 / m per fog_density unit picked by eye, not taken from the game's fog shader
    XMFLOAT4 fog{fogTint[0] * fogLum, fogTint[1] * fogLum, fogTint[2] * fogLum,
                 renderer.view.fog ? getf(env, "fog_density", 1) * 0.0006f : 0};
    renderer.fogParams = {getf(env, "fog_base_height", 0), getf(env, "fog_falloff_height", 50),
                          getf(env, "fog_start_distance", 0), renderer.gameLighting ? 1.f : 0.f};
    return fog;
}

// Game view: the aerial perspective constants, as the game's sun_lighting.ps gets them, and the cloud shadows.
static void aerial_constants(Vfs& vfs, Renderer& renderer, const bc::Node* env, XMFLOAT3 sun) {
    float fogTintLinear[4] = {1, 1, 1, 1};
    getv(env, "fog_tint", fogTintLinear, 3);
    gamma3(fogTintLinear);
    renderer.apA = {getf(env, "fog_density", 0) * 0.001f, getf(env, "fog_base_height", 0),
                    1 / std::max(getf(env, "fog_falloff_height", 50), 1e-3f), getf(env, "fog_start_distance", 0)};
    renderer.apB = {fogTintLinear[0], fogTintLinear[1], fogTintLinear[2], getf(env, "fog_mie_phase_function_g", 0.76f)};
    renderer.apC = {getf(env, "fog_shadow_distance", 0), 0, 0,
                    renderer.gameLighting && atm_bind_scattering(renderer) ? 1.f : 0.f};
    ID3D11ShaderResourceView* clouds =
        renderer.gameLighting && getf(env, "use_cloud_shadows", 0) > 0 && env->child("sky_clouds_texture")
            ? texture(vfs, renderer, env->child("sky_clouds_texture")->text(), false)
            : nullptr;
    float rounds = getf(env, "clouds_rounds_per_minute", 0) / 60 * render_milliseconds(renderer) / 1000.f +
                   getf(env, "sky_clouds_rotation", 0) / 360;
    renderer.apE = {-sun.x, -sun.y, -sun.z, getf(env, "cloud_altitude", 4)};
    renderer.apF = {getf(env, "cloud_shadow_opacity", 1), getf(env, "cloud_shadow_opacity_power", 1),
                    rounds - floorf(rounds), clouds ? 1.f : 0.f};
    if (clouds)
        renderer.ctx->PSSetShaderResources(6, 1, &clouds);
    renderer.apD = {getf(env, "translucency_dir_scale", 0), getf(env, "translucency_amb_scale", 0),
                    getf(env, "translucency_normal_distortion", 0), getf(env, "translucency_dir_power", 1)};
}

// A 0.47 map's own fog model: its constants for the shaders and the sky's horizon colour in fog; returns its zenith.
static XMFLOAT4 fog_047(Renderer& renderer, const bc::Node* env, XMFLOAT4& fog) {
    // shortcut: colours are 0.47's display colours put through the inverse of this view's tone curve, not 0.47's
    // exposure / LUT pipeline; the sky is a gradient (fog colour -> ambient sky hue), not 0.47's sky textures.
    auto shown = [](float value) {
        float linear = powf(std::clamp(value, 0.f, 0.98f), 2.2f), quadA = 2.51f - 2.43f * linear,
              quadB = 0.03f - 0.59f * linear;
        return (-quadB + sqrtf(quadB * quadB + 4 * quadA * 0.14f * linear)) / (2 * quadA);
    };
    float mieColor[4] = {0.5f, 0.55f, 0.6f, 1}, sunColor047[4] = {1, 1, 1, 1}, ambientHigh[4] = {0.4f, 0.5f, 0.7f, 1};
    getv(env, "mie_fog_color", mieColor, 3);
    getv(env, "sun_color", sunColor047, 3);
    getv(env, "height_based_ambient_high_color", ambientHigh, 3);
    float smax = std::max({sunColor047[0], sunColor047[1], sunColor047[2], 1e-4f}),
          hmax = std::max({ambientHigh[0], ambientHigh[1], ambientHigh[2], 1e-4f}),
          mmax = std::max({mieColor[0], mieColor[1], mieColor[2], 0.05f});
    renderer.apA = {renderer.view.fog ? getf(env, "mie_fog_density", 0) : 0, getf(env, "mie_fog_base_height", 0),
                    1 / std::max(getf(env, "mie_fog_falloff_height", 50), 1e-3f),
                    getf(env, "mie_fog_near_distance", 0)};
    renderer.apB = {shown(mieColor[0]), shown(mieColor[1]), shown(mieColor[2]),
                    shown(std::min(getf(env, "mie_fog_bias", 0) * smax, 0.98f))};
    renderer.apC = {getf(env, "mie_fog_far_distance", 500), std::max(getf(env, "mie_fog_sun_color_falloff", 1), 1e-3f),
                    1, 0};
    renderer.apD = {renderer.view.fog ? getf(env, "rayleigh_fog_density", 0) : 0,
                    getf(env, "rayleigh_fog_near_distance", 0), getf(env, "rayleigh_fog_far_distance", 1000), 0};
    renderer.apG = {sunColor047[0] / smax, sunColor047[1] / smax, sunColor047[2] / smax, 0};
    XMFLOAT4 sky047 = {shown(ambientHigh[0] / hmax * mmax), shown(ambientHigh[1] / hmax * mmax),
                       shown(ambientHigh[2] / hmax * mmax), 1};
    fog.x = renderer.apB.x;
    fog.y = renderer.apB.y;
    fog.z = renderer.apB.z;  // the sky's horizon colour
    return sky047;
}

// The sky's zenith colour: mean probe light from straight up (SH9 at +y), times sky_tint / sky_intensity.
static void sky_zenith(const Project& project, Renderer& renderer, const bc::Node* env, float evMul) {
    XMFLOAT3 up{0, 0, 0};
    int count = 0;
    for (auto& probe : project.probes) {
        up.x += 0.282095f * probe.sh[0].x - 0.488603f * probe.sh[1].x - 0.315392f * probe.sh[6].x -
                0.546274f * probe.sh[8].x;
        up.y += 0.282095f * probe.sh[0].y - 0.488603f * probe.sh[1].y - 0.315392f * probe.sh[6].y -
                0.546274f * probe.sh[8].y;
        up.z += 0.282095f * probe.sh[0].z - 0.488603f * probe.sh[1].z - 0.315392f * probe.sh[6].z -
                0.546274f * probe.sh[8].z;
        count++;
    }
    float scale = count ? evMul * getf(env, "sky_intensity", 1) / count : 0;
    float skyTint[4] = {1, 1, 1, 1};
    getv(env, "sky_tint", skyTint, 3);
    gamma3(skyTint);
    renderer.skyTop = {std::max(0.f, up.x * scale * skyTint[0]), std::max(0.f, up.y * scale * skyTint[1]),
                       std::max(0.f, up.z * scale * skyTint[2]), 0};
}

// The shadow maps: 400 m around the camera, re-rendered when the camera moves 40 m or the scene changes, and a far
// cascade of 2 km.
static void shadow_pass(Editor& editor, Renderer& renderer, const FrameLight& light, FXMVECTOR camPos) {
    XMFLOAT3 snapped{floorf(renderer.cam.pos.x / 40) * 40, 0, floorf(renderer.cam.pos.z / 40) * 40};
    if (renderer.top)
        snapped = {renderer.topCenter.x, 0, renderer.topCenter.y};
    if (!renderer.shadowDirty && snapped.x == renderer.shadowCenter.x && snapped.z == renderer.shadowCenter.z)
        return;
    renderer.shadowCenter = snapped;
    renderer.shadowDirty = false;
    const XMFLOAT3& sun = light.sun;
    float midY = (editor.project.bmin.y + editor.project.bmax.y) * 0.5f;
    XMVECTOR center = XMVectorSet(snapped.x, midY, snapped.z, 1), sunVec = XMLoadFloat3(&sun);
    XMMATRIX shadowView = XMMatrixLookToLH(
        center + sunVec * 1500, -sunVec, std::fabs(sun.y) > 0.99f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0));
    float extent = renderer.top ? std::max(400.f, renderer.topSize * 1.8f) : 400.f;
    XMMATRIX shadowProj = XMMatrixOrthographicLH(extent, extent, 1, 3000);
    XMStoreFloat4x4(&renderer.shadowVP, shadowView * shadowProj);
    ID3D11ShaderResourceView* noTextures[4] = {};
    renderer.ctx->PSSetShaderResources(0, 4, noTextures);
    renderer.ctx->OMSetRenderTargets(0, nullptr, renderer.shadowDsv);
    renderer.ctx->ClearDepthStencilView(renderer.shadowDsv, D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT shadowViewport{0, 0, (float)SHADOW, (float)SHADOW, 0, 1};
    renderer.ctx->RSSetViewports(1, &shadowViewport);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    set_frame(renderer, renderer.shadowVP, light.evMul, sun, light.sunOn, light.sunCol, light.fog);
    draw_instances(editor, renderer, nullptr, true, camPos);
    // far cascade: 2 km square (the game: 6 cascades out to 8 % of its far plane, shadow_quality_config.cfg);
    // no grass (last_grass_shadow_cascade 1)
    XMFLOAT3 farSnapped{floorf(renderer.cam.pos.x / 200) * 200, 0, floorf(renderer.cam.pos.z / 200) * 200};
    XMVECTOR center2 = XMVectorSet(farSnapped.x, midY, farSnapped.z, 1);
    XMMATRIX farView = XMMatrixLookToLH(center2 + sunVec * 4000, -sunVec,
                                        std::fabs(sun.y) > 0.99f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0));
    XMStoreFloat4x4(&renderer.shadowVP2, farView * XMMatrixOrthographicLH(2000, 2000, 1, 8000));
    renderer.ctx->OMSetRenderTargets(0, nullptr, renderer.shadowDsv2);
    renderer.ctx->ClearDepthStencilView(renderer.shadowDsv2, D3D11_CLEAR_DEPTH, 1, 0);
    set_frame(renderer, renderer.shadowVP2, light.evMul, sun, light.sunOn, light.sunCol, light.fog);
    draw_instances(editor, renderer, nullptr, true, camPos, 0, false);
}

// The camera's (or the top view's) view and projection; their product goes to the renderer's viewProj.
static void camera_matrices(Renderer& renderer, UINT width, UINT height, XMMATRIX& view, XMMATRIX& proj) {
    XMVECTOR camPos = XMLoadFloat3(&renderer.cam.pos);
    XMVECTOR forward = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                                   cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
    view = XMMatrixLookToLH(camPos, forward, XMVectorSet(0, 1, 0, 0));
    proj = XMMatrixPerspectiveFovLH(renderer.fovY, (float)width / height, 0.1f, 4000);
    if (renderer.top) {  // north (+z) up, east (+x) right
        view = XMMatrixLookToLH(XMVectorSet(renderer.topCenter.x, 3000, renderer.topCenter.y, 1),
                                XMVectorSet(0, -1, 0, 0), XMVectorSet(0, 0, 1, 0));
        proj = XMMatrixOrthographicLH(renderer.topSize * width / height, renderer.topSize, 1, 6000);
    }
    XMStoreFloat4x4(&renderer.viewProj, view * proj);
}

// Clears the target to the sky colour and draws the sky (the game's own sky in the game view when it can).
static void sky_pass(Editor& editor, Renderer& renderer, const FrameLight& light, UINT width, UINT height,
                     ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv) {
    float skyCol[4] = {light.fog.x * 1.1f, light.fog.y * 1.1f, light.fog.z * 1.2f, 1};
    if (renderer.view.unlit) {
        skyCol[0] = 0.25f;
        skyCol[1] = 0.3f;
        skyCol[2] = 0.35f;
    }
    for (int channel = 0; channel < 3; channel++)
        skyCol[channel] = std::min(skyCol[channel], 1.f);
    renderer.ctx->OMSetRenderTargets(1, &rtv, dsv);
    renderer.ctx->ClearRenderTargetView(rtv, skyCol);
    renderer.ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, (float)width, (float)height, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    set_frame(renderer, renderer.viewProj, light.evMul, light.sun, light.sunOn, light.sunCol, light.fog);
    if (renderer.view.unlit)
        return;
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    renderer.ctx->RSSetState(renderer.rsNone);
    renderer.ctx->IASetInputLayout(nullptr);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (!(renderer.gameLighting &&
          atm_sky(editor.project, editor.vfs, renderer, renderer.viewProj, renderer.cam.pos, light.evMul))) {
        renderer.ctx->VSSetShader(renderer.skyVs, nullptr, 0);
        renderer.ctx->PSSetShader(renderer.skyPs, nullptr, 0);
        renderer.ctx->VSSetConstantBuffers(0, 1, &renderer.cbFrame);
        renderer.ctx->PSSetConstantBuffers(0, 1, &renderer.cbFrame);
        renderer.ctx->Draw(3, 0);
    }
}

struct SceneTarget {
    ID3D11RenderTargetView* rtv;
    const SceneDepth& depth;
    UINT width, height;
};

// The meshes: opaque, the projected decals, the placement ghost, then mesh decals, then glass and water, then the
// anomaly effects.
static void mesh_pass(Editor& editor, Renderer& renderer, const SceneTarget& target, const BoundingFrustum* drawFrustum,
                      FXMMATRIX view, FXMVECTOR camPos) {
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    renderer.ctx->PSSetShaderResources(3, 1, &renderer.shadowSrv);
    renderer.ctx->PSSetShaderResources(7, 1, &renderer.shadowSrv2);
    renderer.ctx->PSSetShaderResources(8, 1, &renderer.probeSrv);
    ID3D11ShaderResourceView* probeGrid[2] = {renderer.probeCellSrv, renderer.probeListSrv};
    renderer.ctx->PSSetShaderResources(23, 2, probeGrid);
    if (renderer.gameLighting) {  // the game's specular lookup table and the probes' reflection cubes
        ID3D11ShaderResourceView* specular[2] = {texture(editor.vfs, renderer, "engine/dfg_1", false),
                                                 renderer.probeCubes.srv};
        renderer.ctx->PSSetShaderResources(17, 2, specular);
    }
    draw_instances(editor, renderer, drawFrustum, false, camPos, 0);
    draw_decals(editor, renderer, target.rtv, target.depth, drawFrustum, target.width, target.height);
    bind_mesh_pipeline(renderer, false);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    if (!renderer.drawingGameView)
        draw_ghost(editor.project, editor.vfs, editor.tools, renderer);
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    draw_instances(editor, renderer, drawFrustum, false, camPos, 1);  // decals, then glass / water: unsorted
    draw_instances(editor, renderer, drawFrustum, false, camPos, 2);
    if (!renderer.drawingGameView && !renderer.top && !renderer.heightPass && !renderer.fxOff)
        anomalies_draw(editor, renderer, view, camPos,
                       ImGui::GetCurrentContext() ? ImGui::GetIO().DeltaTime : 1 / 60.f);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    // Both shadow maps are depth targets in the next frame's shadow pass: leave no slot reading them.
    ID3D11ShaderResourceView* none = nullptr;
    renderer.ctx->PSSetShaderResources(3, 1, &none);
    renderer.ctx->PSSetShaderResources(7, 1, &none);
}

// The object markers: boxes (near the camera or selected), respawn crosses in the map view, probe volumes.
static void marker_lines(Editor& editor, Renderer& renderer, FXMVECTOR camPos) {
    for (auto& inst : editor.project.inst) {
        if (!inst_shown(editor, inst))
            continue;
        bool selected = is_selected(editor, inst.list, inst.index);
        if (inst.list == L_VISUAL) {
            if (selected)
                box_lines(renderer, XMMatrixIdentity(), inst.wmin, inst.wmax, rgba({1, 0.8f, 0.1f}));
            continue;
        }
        if (renderer.top) {  // map view: respawns as team-coloured crosses, nothing else
            if (inst.list != L_RESPAWN)
                continue;
            int team = (int)getf(obj(editor.project, inst.list, inst.index), "team", 0);
            uint32_t col = rgba(team == 0 ? XMFLOAT3{0.2f, 0.5f, 1} : XMFLOAT3{1, 0.25f, 0.2f});
            float armLength = renderer.topSize / 150;
            line(renderer, {inst.pos.x - armLength, inst.pos.y + 1, inst.pos.z - armLength},
                 {inst.pos.x + armLength, inst.pos.y + 1, inst.pos.z + armLength}, col);
            line(renderer, {inst.pos.x - armLength, inst.pos.y + 1, inst.pos.z + armLength},
                 {inst.pos.x + armLength, inst.pos.y + 1, inst.pos.z - armLength}, col);
            continue;
        }
        if (XMVectorGetX(XMVector3Length(XMLoadFloat3(&inst.pos) - camPos)) > kMarkerDist && !selected)
            continue;
        if (inst.type == "environment_probe" && editor.hideProbes)
            continue;
        if (inst.type == "decal" && renderer.view.decals) {
            // A drawn decal shows itself: its marker only when selected, with the box it projects in.
            if (selected) {
                box_lines(renderer, XMMatrixIdentity(), inst.wmin, inst.wmax, rgba({1, 0.8f, 0.1f}));
                decal_box_lines(editor, renderer, {inst.list, inst.index}, rgba(color_of_type("decal"), 0.9f));
            }
            continue;
        }
        XMFLOAT3 color = selected ? XMFLOAT3{1, 0.8f, 0.1f}
                                  : color_of_type(inst.list == L_RESPAWN ? "respawn"
                                                  : inst.list == L_ZONE  ? "zone"
                                                                         : inst.type);
        box_lines(renderer, XMMatrixIdentity(), inst.wmin, inst.wmax, rgba(color));
        if (inst.type == "environment_probe" && (selected || inst.list == L_CLIENT)) {
            bc::Node* object = obj(editor.project, inst.list, inst.index);
            float rotation[3] = {0, 0, 0}, position[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
            getv(object, "rotation", rotation);
            getv(object, "position", position);
            getv(object, "scale", scale);
            if (selected)
                box_lines(renderer, rotation_of(rotation) * XMMatrixTranslation(position[0], position[1], position[2]),
                          {-scale[0], -scale[1], -scale[2]}, {scale[0], scale[1], scale[2]}, rgba(color, 0.8f));
        }
    }
}

// The editor's other lines: tools, the game view's frame, anomalies, sounds and the ground.
static void editor_lines(Editor& editor, Renderer& renderer, UiState& ui, FXMVECTOR camPos) {
    tool_lines(editor, renderer);
    gv_lines(editor.settings, renderer);
    if (!renderer.top && !renderer.fxOff)
        anomaly_lines(editor.project, editor.anomalies, renderer, camPos);
    if (!renderer.top) {
        sound_lines(editor, renderer, ui, camPos);
        terrain_lines(editor, renderer);
    }
}

// Draws coloured vertices (LineV) with the line shaders: a line or triangle list, depth tested but not written,
// with a rasterizer state (null: both sides).
void draw_vertices(const Renderer& renderer, ID3D11Buffer* buffer, UINT count, D3D11_PRIMITIVE_TOPOLOGY topology,
                   ID3D11RasterizerState* rasterizer) {
    UINT stride = sizeof(LineV), offset = 0;
    renderer.ctx->IASetInputLayout(renderer.lineLayout);
    renderer.ctx->IASetPrimitiveTopology(topology);
    renderer.ctx->IASetVertexBuffers(0, 1, &buffer, &stride, &offset);
    renderer.ctx->VSSetShader(renderer.lineVs, nullptr, 0);
    renderer.ctx->PSSetShader(renderer.linePs, nullptr, 0);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    renderer.ctx->RSSetState(rasterizer ? rasterizer : renderer.rsNone);
    renderer.ctx->Draw(count, 0);
}
// Uploads and draws the lines (the buffer grows as needed).
void draw_lines(Renderer& renderer) {
    if (renderer.lines.empty())
        return;
    if (renderer.lines.size() > renderer.lineCap) {
        release(renderer.lineVb);
        renderer.lineCap = (UINT)renderer.lines.size() * 2;
        D3D11_BUFFER_DESC bufferDesc{renderer.lineCap * (UINT)sizeof(LineV),
                                     D3D11_USAGE_DYNAMIC,
                                     D3D11_BIND_VERTEX_BUFFER,
                                     D3D11_CPU_ACCESS_WRITE,
                                     0,
                                     0};
        renderer.dev->CreateBuffer(&bufferDesc, nullptr, &renderer.lineVb);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.lineVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, renderer.lines.data(), renderer.lines.size() * sizeof(LineV));
    renderer.ctx->Unmap(renderer.lineVb, 0);
    draw_vertices(renderer, renderer.lineVb, (UINT)renderer.lines.size(), D3D11_PRIMITIVE_TOPOLOGY_LINELIST, nullptr);
}

// The map's light for a frame: the sun's direction and colour from its environment, the exposure factor from its
// ambient light and the fog (also sets the shaders' fog and sun hue constants).
FrameLight frame_light(Project& project, Renderer& renderer) {
    bc::Node* env = env_node(project);
    FrameLight light;
    light.sun = sun_dir(project, renderer);
    light.sunOn = (getf(env, "use_sun", 1) > 0 && light.sun.y > 0) ? 1.f : 0.f;
    float ambient = avg_ambient(project);
    light.evMul = frame_exposure(renderer, env, ambient);
    light.sunCol = sun_colour(project, renderer, env, ambient);
    light.fog = fog_of(renderer, env, ambient, light.evMul);
    return light;
}

// The scene's layers into a target: sun, exposure, fog and sky from the environment, the shadow maps, the sky and the
// meshes (opaque, decals, transparent) with the effects.
static void scene_layers(Editor& editor, Renderer& renderer, const SceneTarget& target) {
    bc::Node* env = env_node(editor.project);
    FrameLight light = frame_light(editor.project, renderer);
    aerial_constants(editor.vfs, renderer, env, light.sun);
    bool env047 = env && env->child("mie_fog_density") &&
                  !renderer.gameLighting;  // a 0.47 map: its own fog model and sky colours
    XMFLOAT4 sky047{0, 0, 0, 0};
    if (env047)
        sky047 = fog_047(renderer, env, light.fog);
    sky_zenith(editor.project, renderer, env, light.evMul);
    if (env047)
        renderer.skyTop = sky047;
    XMVECTOR camPos = XMLoadFloat3(&renderer.cam.pos);
    if (renderer.view.shadows && light.sunOn > 0)
        shadow_pass(editor, renderer, light, camPos);
    XMMATRIX view;
    XMMATRIX proj;
    camera_matrices(renderer, target.width, target.height, view, proj);
    BoundingFrustum frustum(proj, false);
    frustum.Transform(frustum, XMMatrixInverse(nullptr, view));
    sky_pass(editor, renderer, light, target.width, target.height, target.rtv, target.depth.dsv);
    mesh_pass(editor, renderer, target, renderer.top ? nullptr : &frustum, view, camPos);
}

// Draws the scene into the target, then the editor's lines (markers, selection, tools). In the "Lit (game)" mode the
// scene goes to an HDR image first, which the game's tone mapping then puts into the target; a headless run draws it
// twice, the first time to measure the exposure, so its picture never depends on the pictures drawn before it.
void render_scene(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, ID3D11RenderTargetView* rtv,
                  const SceneDepth& depth) {
    sync_sel(editor);
    ID3D11RenderTargetView* hdr = game_look_on(renderer) ? game_look_begin(editor, renderer, width, height) : nullptr;
    SceneTarget target{hdr ? hdr : rtv, depth, width, height};
    if (hdr && renderer.clockStopped) {
        bool keepFx = renderer.fxOff;
        renderer.fxOff = true;  // the effects step their particles once per picture
        scene_layers(editor, renderer, target);
        renderer.fxOff = keepFx;
        game_look_measure(editor, renderer);
    }
    scene_layers(editor, renderer, target);
    if (hdr)
        game_look_end(editor, renderer, rtv, depth);
    XMVECTOR camPos = XMLoadFloat3(&renderer.cam.pos);
    renderer.lines.clear();
    if (!renderer.drawingGameView) {
        marker_lines(editor, renderer, camPos);
        editor_lines(editor, renderer, ui, camPos);
    }
    draw_lines(renderer);
}
