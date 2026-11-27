// The selected texture read whole a part per frame within the frame's budget, made into a texture with all its mip
// levels, and drawn into a square picture as a TextureView says.
#pragma once
#include "browser/asset_index.h"
#include "browser/texture_view.h"
#include "render/preview_target.h"
#include "render/textures.h"

// needed: the bytes to read (a cube map: its first face). readMs: the reading's work in all; worstSliceMs: its
// slowest slice.
struct TexturePreview {
    std::string name, file;
    DdsInfo info;
    std::vector<uint8_t> bytes;
    uint64_t needed = 0;
    bool loaded = false, failed = false;
    ID3D11ShaderResourceView* texture = nullptr;
    PreviewTarget target;
    std::string drawn;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* constants = nullptr;
    ID3D11SamplerState *linear = nullptr, *point = nullptr;
    double readMs = 0, worstSliceMs = 0, createMs = 0, compileMs = 0, drawMs = 0, worstDrawMs = 0;
};

void texture_preview_show(TexturePreview& preview, const std::string& name, const std::string& file);
bool texture_preview_load(const Vfs& vfs, const Renderer& renderer, TexturePreview& preview, Deadline deadline);
ID3D11ShaderResourceView* texture_preview_draw(Log& log, Renderer& renderer, TexturePreview& preview,
                                               const TextureView& view, int size);
void texture_preview_release(TexturePreview& preview);
