// Offscreen captures: the collision height map, textures as BMP files.
#pragma once
#include "core/common.h"
#include "render/device.h"

// An offscreen scene picture for the decal checks.
struct ScenePicture {
    UINT width = 0, height = 0;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    SceneDepth depth;
    ID3D11Query* done = nullptr;
};

ScenePicture make_scene_picture(const Renderer& renderer, UINT width, UINT height);
void release_scene_picture(ScenePicture& picture);
std::vector<uint8_t> render_scene_picture(Editor& editor, Renderer& renderer, UiState& ui, const ScenePicture& picture);

std::vector<uint8_t> read_rgba(const Renderer& renderer, ID3D11Texture2D* src, UINT width, UINT height);
void write_bmp_pixels(const fs::path& out, const std::vector<uint8_t>& rgba, UINT width, UINT height);
void write_bmp(const Renderer& renderer, const fs::path& out, ID3D11Texture2D* src, UINT width, UINT height);
bool write_heightmap(Editor& editor, Renderer& renderer, const fs::path& out, float cell, bool water = false);
