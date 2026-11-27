// A square picture the browser's previews and the particle shots draw into.
#pragma once
#include "core/common.h"

// An sRGB target read through a plain view: ImGui takes the encoded bytes.
struct PreviewTarget {
    int size = 0;
    ID3D11Texture2D *texture = nullptr, *depth = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
};

void preview_target_make(Renderer& renderer, PreviewTarget& target, int size);
void preview_target_release(PreviewTarget& target);
