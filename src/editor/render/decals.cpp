// Projected decals after the game's deferred decal stage, but forward: lit like the surface, blended over the scene.
#include "render/decals.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/decals.h"
#include "project/project.h"
#include "project/selection.h"
#include "project/visibility.h"
#include "render/materials.h"
#include "render/renderer.h"
#include "render/scene.h"

// Compiled after the scene shaders (render/device.cpp): it uses their constants, lighting and fog.
static const char* kDecalShader = R"(
// Must match DecalCB in the C++ code.
cbuffer Decal : register(b2) {
    float4x4 boxToWorld;    // the cube from -1 to 1 onto the decal's box
    float4x4 worldToBox;
    float4 decalAxis;       // xyz: the projection axis (world, unit length); w: target width in pixels
    float4 decalSide;       // xyz: the box's x axis (u grows along it); w: target height in pixels
    float4 decalUp;         // xyz: the box's y axis (v grows against it)
    float4 decalCut;        // x: fade start, y: clip above, z: albedo_alpha, w: alpha_clip_reference
    float4 decalMaterial;   // xyz: normal_multiplier; w: + 1 a normal map, + 2 consider_albedo_opaque
};
Texture2D<float> tSceneDepth : register(t15);

// The corners of the cube's six faces, two triangles each (faces on the low side of an axis, then the high side).
static const float2 kFaceCorners[12] = {
    float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1),
    float2(-1, -1), float2(1, 1), float2(-1, 1), float2(-1, -1), float2(1, -1), float2(1, 1)};

float4 vs_decal(uint vertexId : SV_VertexID) : SV_Position {
    uint face = vertexId / 6;
    uint axis = face / 2;
    uint high = face & 1;
    float2 corner = kFaceCorners[high * 6 + vertexId % 6];
    float3 cube = axis == 0 ? float3(high ? 1 : -1, corner.x, corner.y)
                : axis == 1 ? float3(corner.y, high ? 1 : -1, corner.x)
                            : float3(corner.x, corner.y, high ? 1 : -1);
    return mul(mul(float4(cube, 1), boxToWorld), viewProj);
}

float3 sceneAt(int2 pixel) {
    float depth = tSceneDepth.Load(int3(pixel, 0));
    float2 ndc = (pixel + 0.5) / float2(decalAxis.w, decalSide.w) * float2(2, -2) + float2(-1, 1);
    float4 world = mul(float4(ndc, depth, 1), invViewProj);
    return world.xyz / world.w;
}
// The scene's surface normal at a pixel from its neighbours' depth: on each axis the nearer neighbour, so an edge
// behind does not bend it; turned toward the camera.
float3 sceneNormal(int2 pixel, float3 center) {
    float3 right = sceneAt(pixel + int2(1, 0)) - center;
    float3 left = center - sceneAt(pixel - int2(1, 0));
    float3 below = sceneAt(pixel + int2(0, 1)) - center;
    float3 above = center - sceneAt(pixel - int2(0, 1));
    float3 alongX = dot(right, right) < dot(left, left) ? right : left;
    float3 alongY = dot(below, below) < dot(above, above) ? below : above;
    float3 normal = normalize(cross(alongY, alongX));
    return dot(normal, camPos.xyz - center) < 0 ? -normal : normal;
}

// The decal on the scene point behind the pixel, lit and blended by its alpha.
float4 ps_decal(float4 screen : SV_Position) : SV_Target {
    int2 pixel = int2(screen.xy);
    float3 worldPos = sceneAt(pixel);
    float3 boxPoint = mul(float4(worldPos, 1), worldToBox).xyz;
    if (any(abs(boxPoint) > 1))
        discard;
    float3 normal = sceneNormal(pixel, worldPos);
    float facing = dot(normal, -decalAxis.xyz);
    if (facing < 0.0001)
        discard;
    float fade = saturate(facing - decalCut.x) * (facing > decalCut.y ? 1 : 0);
    float2 uv = float2(boxPoint.x * 0.5 + 0.5, 0.5 - boxPoint.y * 0.5);
    float4 albedo = tAlbedo.Sample(sWrap, uv);
    float alpha = (decalMaterial.w >= 2 ? 1 : albedo.a) * decalCut.z;
    if (alpha - decalCut.w < 0.001)
        discard;
    alpha *= fade;
    float3 litNormal = normal;
    if (opts.x > 0 && fmod(decalMaterial.w, 2) >= 1) {
        // The decal's normal map (x, y in a and g, z rebuilt, times normal_multiplier) in the box's frame, mixed
        // into the surface normal by the decal's alpha. Not confirmed against the game: the sign of the texture's y.
        float2 normalXy = tNormal.Sample(sWrap, uv).ag * 2 - 1;
        float3 tangentNormal = float3(normalXy, sqrt(saturate(1 - dot(normalXy, normalXy)))) * decalMaterial.xyz;
        float3 decalNormal = normalize(tangentNormal.x * decalSide.xyz + tangentNormal.y * decalUp.xyz
                                       - tangentNormal.z * decalAxis.xyz);
        litNormal = normalize(lerp(normal, decalNormal, alpha));
    }
    // Not confirmed against the game: a decal keeps the default smoothness and metalness (0.25, 0).
    float3 color = litColor(albedo.rgb * albedoColor.rgb, worldPos, litNormal, normal, 0, float2(0.25, 0));
    return float4(lerp(color, tint.rgb, tint.a), saturate(alpha));
}
)";

// Register b2; must match cbuffer Decal in kDecalShader.
struct DecalCB {
    XMFLOAT4X4 boxToWorld, worldToBox;
    XMFLOAT4 axis, side, up, cut, material;
};

struct VisibleDecal {
    Decal decal;
    const Inst* inst;
};

// The depth-stencil state of the opaque pass: depth as before, the stencil replaced by each object's surface kind
// (the stencil reference draw_instances sets per object).
ID3D11DepthStencilState* surface_writing_state(Renderer& renderer) {
    if (!renderer.decals.opaqueWrite) {
        D3D11_DEPTH_STENCIL_DESC desc{};
        desc.DepthEnable = TRUE;
        desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        desc.DepthFunc = D3D11_COMPARISON_LESS;
        desc.StencilEnable = TRUE;
        desc.StencilReadMask = 0xff;
        desc.StencilWriteMask = 0xff;
        desc.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE,
                          D3D11_COMPARISON_ALWAYS};
        desc.BackFace = desc.FrontFace;
        renderer.dev->CreateDepthStencilState(&desc, &renderer.decals.opaqueWrite);
    }
    return renderer.decals.opaqueWrite;
}
// Depth test greater-or-equal without writing (the box's back faces behind the scene point, so it also works with
// the camera inside the box); the stencil passes where the pixel's kind is one of these (0 < kind & kinds).
static ID3D11DepthStencilState* surface_test_state(Renderer& renderer, uint8_t surfaces) {
    ID3D11DepthStencilState*& state = renderer.decals.surfaceTests[surfaces & SURFACE_ALL];
    if (!state) {
        D3D11_DEPTH_STENCIL_DESC desc{};
        desc.DepthEnable = TRUE;
        desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        desc.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        desc.StencilEnable = TRUE;
        desc.StencilReadMask = surfaces;
        desc.StencilWriteMask = 0;
        desc.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_LESS};
        desc.BackFace = desc.FrontFace;
        renderer.dev->CreateDepthStencilState(&desc, &state);
    }
    return state;
}
static void init_decal_pass(Renderer& renderer) {
    DecalPass& pass = renderer.decals;
    pass.initialized = true;
    ID3DBlob* code = compile_scene_shader(kDecalShader, "vs_decal", "vs_5_0");
    renderer.dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pass.vs);
    release(code);
    code = compile_scene_shader(kDecalShader, "ps_decal", "ps_5_0");
    renderer.dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pass.ps);
    release(code);
    D3D11_BUFFER_DESC bufferDesc{
        sizeof(DecalCB), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    renderer.dev->CreateBuffer(&bufferDesc, nullptr, &pass.cb);
    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_FRONT;
    rasterDesc.DepthClipEnable = TRUE;
    renderer.dev->CreateRasterizerState(&rasterDesc, &pass.backFaces);
}

// The shown, enabled decals inside the frustum and big enough to see from the camera (the top view draws them all),
// in draw order.
static std::vector<VisibleDecal> visible_decals(Editor& editor, const Renderer& renderer,
                                                const BoundingFrustum* frustum) {
    std::vector<VisibleDecal> found;
    std::vector<std::pair<int, int>> order;
    for (const Inst& inst : editor.project.inst) {
        if (inst.list != L_CLIENT || inst.type != "decal" || !inst_shown(editor, inst))
            continue;
        const bc::Node* object = obj(editor.project, inst.list, inst.index);
        Decal decal = read_decal(*object);
        if ((!renderer.top && decal_too_small(decal, renderer.cam.pos)) || !getf(object, "is_enabled", 1))
            continue;
        XMFLOAT3 boundsMin, boundsMax;
        decal_bounds(decal, boundsMin, boundsMax);
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMLoadFloat3(&boundsMin), XMLoadFloat3(&boundsMax));
        if (frustum && !frustum->Intersects(box))
            continue;
        order.push_back({decal.priority, (int)found.size()});
        found.push_back({std::move(decal), &inst});
    }
    sort_by_priority(order);
    std::vector<VisibleDecal> sorted;
    sorted.reserve(found.size());
    for (const auto& [priority, index] : order)
        sorted.push_back(std::move(found[index]));
    return sorted;
}

static void set_decal_constants(Renderer& renderer, const Decal& decal, const Material& mat, UINT width, UINT height) {
    DecalCB constants;
    XMMATRIX boxToWorld = decal_box_to_world(decal);
    XMStoreFloat4x4(&constants.boxToWorld, XMMatrixTranspose(boxToWorld));
    XMStoreFloat4x4(&constants.worldToBox, XMMatrixTranspose(XMMatrixInverse(nullptr, boxToWorld)));
    XMMATRIX turn = rotation_of(&decal.rotation.x);
    XMFLOAT3 side, up, axis;
    XMStoreFloat3(&side, turn.r[0]);
    XMStoreFloat3(&up, turn.r[1]);
    XMStoreFloat3(&axis, turn.r[2]);
    DecalCutoffs cutoffs = decal_cutoffs(decal);
    constants.axis = {axis.x, axis.y, axis.z, (float)width};
    constants.side = {side.x, side.y, side.z, (float)height};
    constants.up = {up.x, up.y, up.z, 0};
    constants.cut = {cutoffs.fadeStart, cutoffs.clipAbove, mat.decalAlpha, mat.decalClip};
    constants.material = {mat.decalNormalScale.x, mat.decalNormalScale.y, mat.decalNormalScale.z,
                          (mat.normal ? 1.f : 0.f) + (mat.decalOpaque ? 2.f : 0.f)};
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.decals.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, &constants, sizeof constants);
    renderer.ctx->Unmap(renderer.decals.cb, 0);
}
// The lighting constants of the decal's surface (register b1, as a mesh gets them).
static void set_light_constants(Editor& editor, Renderer& renderer, const VisibleDecal& visible, const Material& mat,
                                const XMFLOAT4 flat[9]) {
    ObjectCB constants{};
    const Inst& inst = *visible.inst;
    const XMFLOAT4* sh = inst.probe >= 0 ? editor.project.probes[inst.probe].sh : flat;
    for (int coefficient = 0; coefficient < 9; coefficient++)
        constants.sh[coefficient] = sh[coefficient];
    bool selected = !renderer.drawingGameView && is_selected(editor, inst.list, inst.index);
    constants.tint = selected ? XMFLOAT4{1.f, 0.6f, 0.1f, 0.35f} : XMFLOAT4{0, 0, 0, 0};
    constants.albedoColor = mat.color;
    for (int slot = 0; slot < 8; slot++)
        constants.pidx[slot] = -1;
    if (renderer.gameLighting) {  // the game lighting's per-pixel probes: those the decal's box overlaps
        XMFLOAT3 boundsMin, boundsMax;
        decal_bounds(visible.decal, boundsMin, boundsMax);
        probes_overlapping(editor.project, boundsMin, boundsMax, constants.pidx);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.cbObject, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, &constants, sizeof constants);
    renderer.ctx->Unmap(renderer.cbObject, 0);
}

// The depth target is bound read-only, so the depth can also be read as a texture.
static void bind_decal_pass(Renderer& renderer, ID3D11RenderTargetView* rtv, const SceneDepth& depth) {
    renderer.ctx->OMSetRenderTargets(1, &rtv, depth.readOnly);
    renderer.ctx->IASetInputLayout(nullptr);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->VSSetShader(renderer.decals.vs, nullptr, 0);
    renderer.ctx->PSSetShader(renderer.decals.ps, nullptr, 0);
    ID3D11Buffer* buffers[3] = {renderer.cbFrame, renderer.cbObject, renderer.decals.cb};
    renderer.ctx->VSSetConstantBuffers(0, 3, buffers);
    renderer.ctx->PSSetConstantBuffers(0, 3, buffers);
    ID3D11SamplerState* samplers[2] = {renderer.sWrap, renderer.sCmp};
    renderer.ctx->PSSetSamplers(0, 2, samplers);
    renderer.ctx->PSSetShaderResources(15, 1, &depth.srv);
    renderer.ctx->RSSetState(renderer.decals.backFaces);
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
}

// After the opaque meshes; needs a depth with a texture view.
void draw_decals(Editor& editor, Renderer& renderer, ID3D11RenderTargetView* rtv, const SceneDepth& depth,
                 const BoundingFrustum* frustum, UINT width, UINT height) {
    auto started = std::chrono::steady_clock::now();
    DecalPass& pass = renderer.decals;
    pass.visible = pass.drawn = 0;
    if (!depth.srv || !renderer.view.decals || renderer.heightPass)
        return;
    std::vector<VisibleDecal> decals = visible_decals(editor, renderer, frustum);
    pass.visible = (int)decals.size();
    if (decals.empty())
        return;
    if (!pass.initialized)
        init_decal_pass(renderer);
    bind_decal_pass(renderer, rtv, depth);
    XMFLOAT4 flat[9];
    ambient_without_probe(editor.project, flat);
    for (const VisibleDecal& visible : decals) {
        const Material* mat = material(editor.vfs, renderer, visible.decal.material);
        if (!mat->projected || !mat->albedo || !visible.decal.surfaces)
            continue;  // the game draws nothing either without a decals stage
        set_decal_constants(renderer, visible.decal, *mat, width, height);
        set_light_constants(editor, renderer, visible, *mat, flat);
        ID3D11ShaderResourceView* textures[3] = {mat->albedo, renderer.white,
                                                 mat->normal ? mat->normal : renderer.flatNormal};
        renderer.ctx->PSSetShaderResources(0, 3, textures);
        renderer.ctx->OMSetDepthStencilState(surface_test_state(renderer, visible.decal.surfaces), 0);
        renderer.ctx->Draw(36, 0);
        pass.drawn++;
    }
    ID3D11ShaderResourceView* none = nullptr;
    renderer.ctx->PSSetShaderResources(15, 1, &none);
    renderer.ctx->OMSetRenderTargets(1, &rtv, depth.dsv);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    pass.cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
