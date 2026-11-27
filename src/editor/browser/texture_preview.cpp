#include "browser/texture_preview.h"
#include "core/log.h"
#include "render/renderer.h"

// A step checks the deadline: a quarter megabyte reads in about a millisecond. kOutside is linear.
static const uint64_t kReadStep = 256 << 10;
static const float kOutside[4] = {0.012f, 0.013f, 0.016f, 1};

// The wrapping sampler repeats the texture when tiled. The target encodes sRGB, so the result is decoded first: the
// picture shows the bytes as stored.
static const char* kTextureShader = R"(
cbuffer View : register(b0) {
    float4 window;   // u, v at the top left; width, height in texture coordinates
    float4 rowRed;   // the picture's red as a weighted sum of the texel's channels
    float4 rowGreen;
    float4 rowBlue;
    float4 options;  // x: mip level, y: checkerboard behind the alpha, z: tiled
    float4 outside;  // the colour around the texture (linear)
};
Texture2D tView : register(t0);
SamplerState sView : register(s0);

struct PixelIn {
    float4 pos : SV_Position;
    float2 picture : TEXCOORD0;
};

// Vertex n of a triangle that covers the picture; picture coordinates 0..1 from its top left.
PixelIn vs(uint id : SV_VertexID) {
    PixelIn output;
    float2 corner = float2((id << 1) & 2, id & 2);
    output.pos = float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
    output.picture = corner;
    return output;
}

// sRGB-encoded values to linear (the target encodes them again).
float3 to_linear(float3 encoded) {
    return encoded <= 0.04045 ? encoded / 12.92 : pow((encoded + 0.055) / 1.055, 2.4);
}

float4 ps(PixelIn input) : SV_Target {
    float2 uv = window.xy + input.picture * window.zw;
    bool inside = all(uv >= 0) && all(uv <= 1);
    if (!inside && options.z < 0.5)
        return outside;
    float4 texel = tView.SampleLevel(sView, uv, options.x);
    float3 colour = float3(dot(texel, rowRed), dot(texel, rowGreen), dot(texel, rowBlue));
    float2 cell = floor(input.pos.xy / 8);
    float checker = fmod(cell.x + cell.y, 2) < 0.5 ? 0.6 : 0.35;
    if (options.y > 0.5)
        colour = lerp(checker.xxx, colour, texel.a);
    return float4(to_linear(saturate(colour)), 1);
}
)";

// Must match the View cbuffer.
struct ViewConstants {
    float window[4];
    float rows[3][4];
    float options[4];
    float outside[4];
};

// Once; false when the shader does not compile.
static bool make_shader(Log& log, Renderer& renderer, TexturePreview& preview) {
    if (preview.vs && preview.ps)
        return true;
    auto started = std::chrono::steady_clock::now();
    ID3DBlob *blob = nullptr, *errors = nullptr;
    for (const char* stage : {"vs", "ps"}) {
        const char* target = stage[0] == 'v' ? "vs_5_0" : "ps_5_0";
        if (FAILED(D3DCompile(kTextureShader, strlen(kTextureShader), "texture_preview", nullptr, nullptr, stage,
                              target, 0, 0, &blob, &errors))) {
            logln(log, errors ? (const char*)errors->GetBufferPointer() : "texture preview shader");
            release(errors);
            return false;
        }
        if (stage[0] == 'v')
            renderer.dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &preview.vs);
        else
            renderer.dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &preview.ps);
        release(blob);
    }
    D3D11_BUFFER_DESC constantDesc{
        sizeof(ViewConstants), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    renderer.dev->CreateBuffer(&constantDesc, nullptr, &preview.constants);
    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    renderer.dev->CreateSamplerState(&samplerDesc, &preview.linear);
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    renderer.dev->CreateSamplerState(&samplerDesc, &preview.point);
    preview.compileMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return preview.vs && preview.ps;
}

// Frees the one shown; the new one is read by texture_preview_load.
void texture_preview_show(TexturePreview& preview, const std::string& name, const std::string& file) {
    if (preview.name == name)
        return;
    release(preview.texture);
    preview.bytes = {};
    preview.info = DdsInfo{};
    preview.needed = 0;
    preview.loaded = preview.failed = false;
    preview.name = name;
    preview.file = file;
    preview.drawn.clear();
}

// In a frame of its own: a 4096 x 4096 texture takes about 5 ms to upload.
static void create_texture(const Renderer& renderer, TexturePreview& preview) {
    auto started = std::chrono::steady_clock::now();
    preview.texture = texture_from_dds_levels(renderer, preview.bytes, preview.info);
    preview.createMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.failed = !preview.texture;
    preview.loaded = !preview.failed;
    preview.bytes = {};
}
// The header first (the bytes the first face needs); once all are read, the next call makes the texture. True once
// it is made or found unreadable (failed).
bool texture_preview_load(const Vfs& vfs, const Renderer& renderer, TexturePreview& preview, Deadline deadline) {
    if (preview.loaded || preview.failed || preview.name.empty())
        return true;
    if (!preview.bytes.empty() && preview.bytes.size() >= preview.needed) {
        create_texture(renderer, preview);
        return true;
    }
    auto started = std::chrono::steady_clock::now();
    std::vector<uint8_t> part;
    if (preview.bytes.empty()) {
        preview.info = vfs.read_range(preview.file, 0, 128, part) ? dds_info(part) : DdsInfo{};
        preview.failed = !preview.info.valid;
        preview.needed = 128 + preview.info.faceBytes;
        preview.bytes = std::move(part);
    }
    while (!preview.failed && preview.bytes.size() < preview.needed && !past(deadline)) {
        uint64_t want = std::min<uint64_t>(kReadStep, preview.needed - preview.bytes.size());
        preview.failed = !vfs.read_range(preview.file, preview.bytes.size(), want, part) || part.empty();
        preview.bytes.insert(preview.bytes.end(), part.begin(), part.end());
    }
    double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.readMs += milliseconds;
    preview.worstSliceMs = std::max(preview.worstSliceMs, milliseconds);
    return preview.failed;
}

static ViewConstants view_constants(const TexturePreview& preview, const TextureView& view) {
    ViewConstants constants{};
    TextureWindow window = texture_window(view, (int)preview.info.width, (int)preview.info.height);
    float corners[4] = {window.u, window.v, window.width, window.height};
    memcpy(constants.window, corners, sizeof corners);
    ChannelMatrix matrix = channel_matrix(view.channel, view.alphaChecker, preview.info.pixelBytes == 1);
    memcpy(constants.rows, matrix.rows, sizeof matrix.rows);
    float options[4] = {(float)view.mip, matrix.checker ? 1.f : 0.f, view.tiled ? 1.f : 0.f, 0};
    memcpy(constants.options, options, sizeof options);
    memcpy(constants.outside, kOutside, sizeof kOutside);
    return constants;
}
// Everything the picture shows, as text: the picture is redrawn only when it changes.
static std::string draw_state(const TexturePreview& preview, const TextureView& view, int size) {
    char text[300];
    snprintf(text, sizeof text, "%s|%d|%g %g %g|%d %d %d %d|%d", preview.name.c_str(), preview.loaded, view.zoom,
             view.panX, view.panY, (int)view.channel, view.mip, view.tiled, view.alphaChecker, size);
    return text;
}
// Point sampling when a texel of the shown mip level covers more than a pixel (the pixels stay sharp), else linear.
static void draw_texture(Renderer& renderer, TexturePreview& preview, const TextureView& view, int size) {
    ViewConstants constants = view_constants(preview, view);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(renderer.ctx->Map(preview.constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        memcpy(mapped.pData, &constants, sizeof constants);
        renderer.ctx->Unmap(preview.constants, 0);
    }
    float texelsAcross = (float)std::max(1u, preview.info.width >> view.mip) * constants.window[2];
    ID3D11SamplerState* sampler = texelsAcross < (float)size ? preview.point : preview.linear;
    renderer.ctx->IASetInputLayout(nullptr);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->VSSetShader(preview.vs, nullptr, 0);
    renderer.ctx->PSSetShader(preview.ps, nullptr, 0);
    renderer.ctx->PSSetConstantBuffers(0, 1, &preview.constants);
    renderer.ctx->PSSetShaderResources(0, 1, &preview.texture);
    renderer.ctx->PSSetSamplers(0, 1, &sampler);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    renderer.ctx->OMSetDepthStencilState(nullptr, 0);
    renderer.ctx->RSSetState(nullptr);
    renderer.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    renderer.ctx->PSSetShaderResources(0, 1, &none);
}

// Draws only when what it shows changed; a texture not loaded yet leaves the picture dark grey.
ID3D11ShaderResourceView* texture_preview_draw(Log& log, Renderer& renderer, TexturePreview& preview,
                                               const TextureView& view, int size) {
    preview_target_make(renderer, preview.target, size);
    std::string state = draw_state(preview, view, size);
    if (state == preview.drawn || !make_shader(log, renderer, preview))
        return preview.target.srv;
    auto started = std::chrono::steady_clock::now();
    renderer.ctx->OMSetRenderTargets(1, &preview.target.rtv, nullptr);
    renderer.ctx->ClearRenderTargetView(preview.target.rtv, kOutside);
    D3D11_VIEWPORT viewport{0, 0, (float)size, (float)size, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    if (preview.loaded)
        draw_texture(renderer, preview, view, size);
    preview.drawn = state;
    preview.drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstDrawMs = std::max(preview.worstDrawMs, preview.drawMs);
    return preview.target.srv;
}

void texture_preview_release(TexturePreview& preview) {
    release(preview.texture);
    release(preview.vs);
    release(preview.ps);
    release(preview.constants);
    release(preview.linear);
    release(preview.point);
    preview_target_release(preview.target);
    preview = TexturePreview{};
}
