// Materials read from the game's .material files.
#pragma once
#include "core/common.h"

struct Material {
    ID3D11ShaderResourceView *albedo = nullptr, *blend = nullptr, *normal = nullptr,
                             *trans = nullptr;  // trans: t_translucency (G-buffer RT0.w = its red)
    float alphaRef = -1;
    bool twoSided = false, vblend = false;
    int pass = 0;            // 0 opaque (g_stage), 1 decal, 2 transparent (forward, water), 3 not drawn (distortion)
    bool multiply = false;   // albedo decal blend_mode 3 (the *_multiply textures)
    bool water = false;      // forward_water stage
    bool castShadow = true;  // g_stage.is_cast_shadow
    XMFLOAT4 color{1, 1, 1, 1};  // albedo colour, a = opacity of blended passes
    // Smoothness and metalness (g_stage): smoothness = x + y x t_smoothness.g, metalness = z + w x t_metalness.g (y, w
    // 0 without the texture); the game's defaults: smoothness 0.25, metalness 0.
    ID3D11ShaderResourceView *smoothness = nullptr, *metalness = nullptr;
    XMFLOAT4 surface{0.25f, 0, 0, 0};
    // decals stage: albedo_alpha, alpha_clip_reference, consider_albedo_opaque (texture alpha ignored),
    // normal_multiplier
    bool projected = false;  // a decals stage: a decal object can draw it
    float decalAlpha = 1, decalClip = 0;
    bool decalOpaque = false;
    XMFLOAT3 decalNormalScale{1, 1, 1};
    // terrain_layered (level_11's ground, imported layered terrain): five tiled albedos blended by a mask; shortcut:
    // the layers' normal maps are not drawn here (flat ground shading), add them when the preview needs the bumps
    // terrain (g_stage_terrain, level_02's and level_04's ground): layers 0-3 by the mask's rgba, each with its normal
    // map, and layer 4 the base albedo (texture_detail_0) overlaid on them
    bool layered = false, terrain = false;
    ID3D11ShaderResourceView *mask = nullptr, *layer[5] = {}, *layerNormal[4] = {};
    float maskTile = 1, layerTile[5] = {1, 1, 1, 1, 1};
    XMFLOAT4 layerColor[5] = {{1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}, {1, 1, 1, 1}};
};

Material* material(Vfs& vfs, Renderer& renderer, const std::string& name);
std::vector<std::string> material_textures(const bc::Node& root);
std::string material_stage_word(const bc::Node& root);
std::string material_albedo(const bc::Node& root);
float pnum(const bc::Node* table, const char* name, float def);
std::string pstr(const bc::Node* table, const char* name);
