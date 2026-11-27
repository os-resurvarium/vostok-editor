// The scene renderer: lines, the mesh pipeline, model previews, shadows, the scene pass.
#pragma once
#include "core/common.h"
#include "render/device.h"
#include "render/models.h"

struct LineV {
    XMFLOAT3 position;
    uint32_t color;
};

struct View {
    float ev = 0;
    bool autoEv = true;
    float sunStrength = 6;
    bool shadows = true, normals = true, fog = true, foliage = true, decals = true, gameLook = true, unlit = false,
         flipBlend = false, debug = false, lightCheck = false;
    float azOffset = 0;
};

struct FrameLight {
    XMFLOAT3 sun;
    float sunOn;
    float evMul;
    XMFLOAT3 sunCol;
    XMFLOAT4 fog;
};

struct PlacedModel {
    const Model* model;
    XMFLOAT4X4 world;
};

void render_model_into(const Renderer& renderer, const Model& model, float time, ID3D11RenderTargetView* rtv,
                       ID3D11DepthStencilView* dsv, float left, float top, float size, bool clear);
void render_models_into(const Renderer& renderer, const std::vector<PlacedModel>& models, float time,
                        ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, float left, float top, float size,
                        bool clear);
FrameLight frame_light(Project& project, Renderer& renderer);
void render_scene(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, ID3D11RenderTargetView* rtv,
                  const SceneDepth& depth);
void line(Renderer& renderer, XMFLOAT3 from, XMFLOAT3 to, uint32_t color);
float avg_ambient(const Project& project);
void ambient_without_probe(Project& project, XMFLOAT4 sh[9]);
void bind_mesh_pipeline(const Renderer& renderer, bool shadow);
void box_lines(Renderer& renderer, FXMMATRIX transform, XMFLOAT3 boundsMin, XMFLOAT3 boundsMax, uint32_t color);
void draw_model(const Renderer& renderer, const Model& model, FXMMATRIX world, const XMFLOAT4* sh, XMFLOAT4 tint,
                bool mirrored, int pass, bool shadow, const int* pidx = nullptr,
                ID3D11RasterizerState* rasterizer = nullptr);
void draw_vertices(const Renderer& renderer, ID3D11Buffer* buffer, UINT count, D3D11_PRIMITIVE_TOPOLOGY topology,
                   ID3D11RasterizerState* rasterizer);
void draw_lines(Renderer& renderer);
uint32_t rgba(XMFLOAT3 color, float alpha = 1);
XMFLOAT3 sun_dir(Project& project, Renderer& renderer);
void draw_instances(Editor& editor, Renderer& renderer, const BoundingFrustum* frustum, bool shadow, FXMVECTOR camPos,
                    int pass = 0, bool grass = true);
void set_frame(const Renderer& renderer, const XMFLOAT4X4& vp, float ev_mul, XMFLOAT3 sun, float sunOn, XMFLOAT3 sunCol,
               XMFLOAT4 fog, bool shadows = true);
