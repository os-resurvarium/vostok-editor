// Projected decals: drawn after the opaque meshes onto the scene depth, limited to the surface kinds the opaque
// pass wrote into the stencil. Game rules and maths: game/decals.h.
#pragma once
#include "core/common.h"
#include "render/device.h"

struct DecalPass {
    bool initialized = false;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11RasterizerState* backFaces = nullptr;
    ID3D11DepthStencilState* surfaceTests[8] = {};  // by SurfaceBits combination
    ID3D11DepthStencilState* opaqueWrite = nullptr;
    int visible = 0, drawn = 0;
    double cpuMs = 0;
};

ID3D11DepthStencilState* surface_writing_state(Renderer& renderer);
void draw_decals(Editor& editor, Renderer& renderer, ID3D11RenderTargetView* rtv, const SceneDepth& depth,
                 const BoundingFrustum* frustum, UINT width, UINT height);
