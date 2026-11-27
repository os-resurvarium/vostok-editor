// Offscreen captures: the collision height map and textures as BMP files.
#include "render/capture.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/project.h"
#include "project/visibility.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"

// The top surface height of every model with collision (opaque surfaces only) as float32 rows (row 0 = max z),
// plus an <out>.json header; NaN = nothing there. `water` draws the water pass instead.
bool write_heightmap(Editor& editor, Renderer& renderer, const fs::path& out, float cell, bool water) {
    AllObjectsShown allShown(editor);  // the heights of every object, hidden or not
    // The area: the level map bounds (or all meshes) plus 20 m, at most 8192 cells a side.
    float boundsMin[3], boundsMax[3];
    if (!getv(&editor.project.root, "levelmap_min", boundsMin) ||
        !getv(&editor.project.root, "levelmap_max", boundsMax) || boundsMax[0] <= boundsMin[0]) {
        boundsMin[0] = editor.project.bmin.x;
        boundsMin[2] = editor.project.bmin.z;
        boundsMax[0] = editor.project.bmax.x;
        boundsMax[2] = editor.project.bmax.z;
    }
    float x0 = std::min(boundsMin[0], boundsMax[0]) - 20, x1 = std::max(boundsMin[0], boundsMax[0]) + 20,
          z0 = std::min(boundsMin[2], boundsMax[2]) - 20, z1 = std::max(boundsMin[2], boundsMax[2]) + 20;
    UINT width = (UINT)ceilf((x1 - x0) / cell), height = (UINT)ceilf((z1 - z0) / cell);
    if (width > 8192 || height > 8192) {
        cell *= std::max(width, height) / 8192.f;
        width = (UINT)ceilf((x1 - x0) / cell);
        height = (UINT)ceilf((z1 - z0) / cell);
    }
    x1 = x0 + width * cell;
    z1 = z0 + height * cell;
    // An orthographic camera looks straight down from 10 m above the highest mesh.
    float top = -1e9f, bottom = 1e9f;
    for (auto& instance : editor.project.inst)
        if (instance.list == L_VISUAL && instance.model && !instance.model->surfaces.empty()) {
            top = std::max(top, instance.wmax.y);
            bottom = std::min(bottom, instance.wmin.y);
        }
    top += 10;
    float nearPlane = 1, farPlane = top - bottom + 20;
    D3D11_TEXTURE2D_DESC textureDesc{
        width, height, 1, 1, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *depthTexture = nullptr, *stagingTexture = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    if (FAILED(renderer.dev->CreateTexture2D(&textureDesc, nullptr, &depthTexture)))
        return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_D32_FLOAT;
    viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateDepthStencilView(depthTexture, &viewDesc, &dsv);
    XMMATRIX view = XMMatrixLookToLH(XMVectorSet((x0 + x1) / 2, top, (z0 + z1) / 2, 1), XMVectorSet(0, -1, 0, 0),
                                     XMVectorSet(0, 0, 1, 0));
    XMMATRIX projection = XMMatrixOrthographicLH(x1 - x0, z1 - z0, nearPlane, farPlane);
    XMFLOAT4X4 viewProjection;
    XMStoreFloat4x4(&viewProjection, view * projection);
    renderer.ctx->OMSetRenderTargets(0, nullptr, dsv);
    renderer.ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, (float)width, (float)height, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLess, 0);
    set_frame(renderer, viewProjection, 1, {0, 1, 0}, 0, {0, 0, 0}, {0, 0, 0, 0}, false);
    renderer.heightPass = true;
    renderer.waterPass = water;
    bool topWas = renderer.top;
    renderer.top = true;
    draw_instances(editor, renderer, nullptr, true, XMVectorZero(), water ? 2 : 0);
    renderer.heightPass = false;
    renderer.waterPass = false;
    renderer.top = topWas;
    // Depth 1 = nothing there.
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.BindFlags = 0;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &stagingTexture);
    renderer.ctx->CopyResource(stagingTexture, depthTexture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(stagingTexture, 0, D3D11_MAP_READ, 0, &mapped);
    std::vector<float> heights((size_t)width * height);
    for (UINT row = 0; row < height; row++)
        for (UINT column = 0; column < width; column++) {
            float depth = ((const float*)((const uint8_t*)mapped.pData + (size_t)row * mapped.RowPitch))[column];
            heights[(size_t)row * width + column] =
                depth >= 1.f ? NAN : top - (nearPlane + depth * (farPlane - nearPlane));
        }
    renderer.ctx->Unmap(stagingTexture, 0);
    release(stagingTexture);
    release(dsv);
    release(depthTexture);
    FILE* file = _wfopen(out.c_str(), L"wb");
    if (!file)
        return false;
    fwrite(heights.data(), 4, heights.size(), file);
    fclose(file);
    char header[400];
    snprintf(header, sizeof header,
             "{\"x0\": %.4f, \"z0\": %.4f, \"x1\": %.4f, \"z1\": %.4f, \"cell\": %.6f, \"w\": %u, \"h\": %u, \"row0\": "
             "\"max z\", \"nan\": \"no collision model\"}\n",
             x0, z0, x1, z1, cell, width, height);
    FILE* headerFile = _wfopen((out.wstring() + L".json").c_str(), L"wb");
    if (headerFile) {
        fwrite(header, 1, strlen(header), headerFile);
        fclose(headerFile);
    }
    return true;
}

// Top row first; the texture must hold 8-bit RGBA pixels (the editor's targets).
std::vector<uint8_t> read_rgba(const Renderer& renderer, ID3D11Texture2D* src, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC textureDesc;
    src->GetDesc(&textureDesc);
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.BindFlags = 0;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    textureDesc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    std::vector<uint8_t> pixels((size_t)width * height * 4);
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &staging);
    renderer.ctx->CopyResource(staging, src);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(renderer.ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        for (UINT row = 0; row < height; row++)
            memcpy(&pixels[(size_t)row * width * 4], (const uint8_t*)mapped.pData + (size_t)row * mapped.RowPitch,
                   (size_t)width * 4);
        renderer.ctx->Unmap(staging, 0);
    }
    release(staging);
    return pixels;
}
// rgba: rows, top row first.
void write_bmp_pixels(const fs::path& out, const std::vector<uint8_t>& rgba, UINT width, UINT height) {
    // BMP rows are bottom-up BGR, padded to a multiple of 4 bytes.
    uint32_t rowSize = (width * 3 + 3) & ~3u;
    std::vector<uint8_t> pixels((size_t)rowSize * height);
    for (UINT row = 0; row < height; row++)
        for (UINT column = 0; column < width; column++) {
            const uint8_t* texel = &rgba[((size_t)row * width + column) * 4];
            uint8_t* pixel = &pixels[(size_t)(height - 1 - row) * rowSize + (size_t)column * 3];
            pixel[0] = texel[2];
            pixel[1] = texel[1];
            pixel[2] = texel[0];
        }
    // The 54-byte header: file header, then a BITMAPINFOHEADER (40 bytes, 1 plane, 24 bits per pixel).
    uint32_t size = 54 + rowSize * height;
    uint8_t header[54] = {'B', 'M'};
    memcpy(header + 2, &size, 4);
    uint32_t value = 54;
    memcpy(header + 10, &value, 4);
    value = 40;
    memcpy(header + 14, &value, 4);
    memcpy(header + 18, &width, 4);
    memcpy(header + 22, &height, 4);
    uint16_t value16 = 1;
    memcpy(header + 26, &value16, 2);
    value16 = 24;
    memcpy(header + 28, &value16, 2);
    FILE* file = _wfopen(out.c_str(), L"wb");
    if (!file)
        return;
    fwrite(header, 1, 54, file);
    fwrite(pixels.data(), 1, pixels.size(), file);
    fclose(file);
}
ScenePicture make_scene_picture(const Renderer& renderer, UINT width, UINT height) {
    ScenePicture picture;
    picture.width = width;
    picture.height = height;
    D3D11_TEXTURE2D_DESC textureDesc{
        width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET,
        0,     0};
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &picture.texture);
    D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateRenderTargetView(picture.texture, &viewDesc, &picture.rtv);
    picture.depth = create_scene_depth(renderer, width, height);
    D3D11_QUERY_DESC queryDesc{D3D11_QUERY_EVENT, 0};
    renderer.dev->CreateQuery(&queryDesc, &picture.done);
    return picture;
}
void release_scene_picture(ScenePicture& picture) {
    release(picture.done);
    release_scene_depth(picture.depth);
    release(picture.rtv);
    release(picture.texture);
}
// Waits for the GPU.
std::vector<uint8_t> render_scene_picture(Editor& editor, Renderer& renderer, UiState& ui,
                                          const ScenePicture& picture) {
    render_scene(editor, renderer, ui, picture.width, picture.height, picture.rtv, picture.depth);
    renderer.ctx->End(picture.done);
    while (renderer.ctx->GetData(picture.done, nullptr, 0, 0) != S_OK)
        std::this_thread::yield();
    return read_rgba(renderer, picture.texture, picture.width, picture.height);
}
void write_bmp(const Renderer& renderer, const fs::path& out, ID3D11Texture2D* src, UINT width, UINT height) {
    write_bmp_pixels(out, read_rgba(renderer, src, width, height), width, height);
}
