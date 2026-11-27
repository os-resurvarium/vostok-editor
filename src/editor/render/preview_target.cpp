#include "render/preview_target.h"
#include "render/renderer.h"

// Again when the side changed.
void preview_target_make(Renderer& renderer, PreviewTarget& target, int size) {
    if (target.size == size)
        return;
    preview_target_release(target);
    D3D11_TEXTURE2D_DESC desc{(UINT)size,
                              (UINT)size,
                              1,
                              1,
                              DXGI_FORMAT_R8G8B8A8_TYPELESS,
                              {1, 0},
                              D3D11_USAGE_DEFAULT,
                              D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                              0,
                              0};
    renderer.dev->CreateTexture2D(&desc, nullptr, &target.texture);
    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateRenderTargetView(target.texture, &rtvDesc, &target.rtv);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    renderer.dev->CreateShaderResourceView(target.texture, &srvDesc, &target.srv);
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    renderer.dev->CreateTexture2D(&desc, nullptr, &target.depth);
    renderer.dev->CreateDepthStencilView(target.depth, nullptr, &target.dsv);
    target.size = size;
}
void preview_target_release(PreviewTarget& target) {
    release(target.srv);
    release(target.rtv);
    release(target.dsv);
    release(target.texture);
    release(target.depth);
    target.size = 0;
}
