// The Direct3D 11 device, its targets, the scene shaders and the shared render states.
#pragma once
#include "core/common.h"

// Shadow map size in texels (near and far cascade).
constexpr UINT SHADOW = 4096;

// Register b0; must match cbuffer Frame in kShader.
struct FrameCB {
    XMFLOAT4X4 viewProj, shadowVP, invViewProj;
    XMFLOAT4 sunDir, sunColor, fogColor, camPos, opts, skyTop, fogParams, apA, apB, apC, apD, apE, apF;
    XMFLOAT4X4 shadowVP2;
    XMFLOAT4 apG;
    XMFLOAT4 probeGrid;
    int probeGridSize[4];
};

// Register b1; must match cbuffer Object in kShader.
struct ObjectCB {
    XMFLOAT4X4 world;
    XMFLOAT4 sh[9];
    XMFLOAT4 tint, mat, albedoColor, mat2;
    XMFLOAT4 lighting;
    XMFLOAT4 layerTile, layerTile2, layerColor[5];
    XMFLOAT4 surface;
};

// The stencil holds each pixel's surface kind for the decals, which test it and read the depth at once.
// A target with only dsv set gets no decals.
struct SceneDepth {
    ID3D11Texture2D* texture = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11DepthStencilView* readOnly = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
};

ID3DBlob* compile_scene_shader(const char* extra, const char* entry, const char* target);
SceneDepth create_scene_depth(const Renderer& renderer, UINT width, UINT height);
void release_scene_depth(SceneDepth& depth);
// The back buffer's views and the scene depth at renderer.width x height; false (and none) on failure.
bool create_targets(Renderer& renderer);
void release_targets(Renderer& renderer);
// debugLog: the debug layer's log file (empty: off); without the Graphics Tools it falls back to a plain device.
bool init_d3d(Renderer& renderer, HWND hwnd, const fs::path& debugLog = {});
