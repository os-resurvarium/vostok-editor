// The Game view and the 3D view's "Lit (game)" mode: the game's final image pipeline, simulated in the editor.
#include "render/gameview.h"
#include "ui/panel_titles.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/atmosphere.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/viewport.h"
#include "ui/theme.h"

void gv_place_here(Renderer& renderer) {
    renderer.gameView.position = renderer.cam.pos;
    renderer.gameView.yaw = renderer.cam.yaw;
    renderer.gameView.pitch = renderer.cam.pitch;
    renderer.gameView.placed = true;
    renderer.gameView.follow = false;
}
// The game view's camera: the editor camera when following (or nothing placed yet), else the preview camera.
static void gv_camera(const Renderer& renderer, XMFLOAT3& position, float& yaw, float& pitch) {
    if (renderer.gameView.follow || !renderer.gameView.placed) {
        position = renderer.cam.pos;
        yaw = renderer.cam.yaw;
        pitch = renderer.cam.pitch;
    } else {
        position = renderer.gameView.position;
        yaw = renderer.gameView.yaw;
        pitch = renderer.gameView.pitch;
    }
}
// Degrees; read once from the play test's user.cfg unless set in the window. Headless runs keep the default, so
// their pictures do not depend on this PC's game settings.
static float gv_fov_h(Settings& settings, Renderer& renderer) {
    if (renderer.gameView.fovH <= 0) {
        renderer.gameView.fovH = 96.5f;  // user.cfg fov 115.56 measured as 96.5 horizontal
        if (settings.wsOpen >= 0 && !settings.headless) {
            // The profile must match PROFILE_NAME in tools/playtest.py.
            fs::path cfg = fs::path(_wgetenv(L"LOCALAPPDATA") ? _wgetenv(L"LOCALAPPDATA") : L".") /
                           L"Survarium-Vostok-playtest" / L"user.cfg";
            if (FILE* file = _wfopen(cfg.c_str(), L"rb")) {
                char line[256];
                while (fgets(line, sizeof line, file)) {
                    float fov;
                    if (sscanf(line, "fov %f", &fov) == 1 && fov > 30 && fov < 180)
                        renderer.gameView.fovH = fov / 1.2f;
                }
                fclose(file);
            }
        }
    }
    return renderer.gameView.fovH;
}

float envf(Project& project, const char* key, float def) {
    return getf(env_node(project), key, def);
}
XMFLOAT4 envv(const Project& project, const char* key, XMFLOAT4 def) {
    float values[4] = {def.x, def.y, def.z, def.w};
    getv(env_node(project), key, values, 4);
    return {values[0], values[1], values[2], values[3]};
}
bool envb(Project& project, const char* key, bool def) {
    bc::Node* field = env_node(project) ? env_node(project)->child(key) : nullptr;
    return field ? field->val != 0 : def;
}

// The filmic tone curve's constants, as the game computes them: x^a / (x^ad * b + c).
static XMFLOAT4 filmic(Project& project) {
    float contrast = std::clamp(envf(project, "tone_mapping_contrast", 1.3f), 0.5f, 2.f),
          shoulder = std::clamp(envf(project, "tone_mapping_shoulder", 0), 0.f, 1.f);
    float mi = std::clamp(envf(project, "tone_mapping_mid_in", 0.28f), 0.001f, 10.f),
          mo = std::clamp(envf(project, "tone_mapping_mid_out", 0.18f), 0.001f, 10.f);
    float hm = std::clamp(envf(project, "tone_mapping_white_point", 2), 1.f, 50.f),
          clip = std::clamp(envf(project, "tone_mapping_white_clip", 0), -5.f, 0.5f);
    float ad = (shoulder * 0.1f + 0.9f) * contrast;
    float hmAd = powf(hm, ad), miAd = powf(mi, ad), miA = powf(mi, contrast), hmA = powf(hm, contrast);
    float den = hmAd * mo - miAd * mo;
    return {contrast, ad, -((miA - hmA * mo) / den) - clip, (miA * hmAd - hmA * mo * miAd) / den};
}
// The white balance matrix (3 x 3, rows) as the game computes it (UE4's WhiteBalance):
// XYZ->sRGB * CAT02 adaptation (source white -> D65) * sRGB->XYZ.
static void white_balance(float temp, float tint, float matrix[9]) {
    // The source white: daylight chromaticity above 4000 K, else the Planckian locus (black body colour).
    float tempScaled = temp * 1.0005563f, xd;
    xd = tempScaled > 7000 ? ((1.9018e6f - 2.0064e9f / tempScaled) / tempScaled + 247.48f) / tempScaled + 0.23704f
                           : ((2.9678e6f - 4.607e9f / tempScaled) / tempScaled + 99.11f) / tempScaled + 0.244063f;
    float yd = xd * 2.87f - 3 * xd * xd - 0.275f;
    float locusU = (temp * 1.2864122e-7f * temp + temp * 1.5411826e-4f + 0.86011773f) /
                   (temp * 7.0814514e-7f * temp + temp * 8.424202e-4f + 1);
    float locusV = (temp * 4.2048168e-8f * temp + temp * 4.2280626e-5f + 0.31739873f) /
                   (1 - temp * 2.8974182e-5f + temp * 1.6145606e-7f * temp);
    float den = 2 * locusU - 8 * locusV + 4, xp = 3 * locusU / den, yp = 2 * locusV / den;  // Planckian locus
    float sx = temp >= 4000 ? xd : xp, sy = temp >= 4000 ? yd : yp;
    // Tint moves the white along the isotherm (perpendicular to the locus).
    float len = sqrtf(locusU * locusU + locusV * locusV), u2 = locusU - locusV / len * tint * 0.05f,
          v2 = locusV + locusU / len * tint * 0.05f;
    float den2 = 2 * u2 - 8 * v2 + 4;
    sx += 3 * u2 / den2 - xp;
    sy += 2 * v2 / den2 - yp;  // along the isotherm

    // Chromaticity (x, y) to XYZ with Y = 1.
    auto xyz = [](float chromaX, float chromaY) {
        return XMFLOAT3{chromaX / chromaY, 1, (1 - chromaX - chromaY) / chromaY};
    };
    XMFLOAT3 sourceWhite = xyz(sx, sy), targetWhite = xyz(0.3127f, 0.329f);
    XMMATRIX toLms = XMMATRIX(0.7328f, 0.4296f, -0.1624f, 0, -0.7036f, 1.6975f, 0.0061f, 0, 0.0030f, 0.0136f, 0.9834f,
                              0, 0, 0, 0, 1);
    XMMATRIX fromLms = XMMatrixInverse(nullptr, toLms);
    XMMATRIX s2x = XMMATRIX(0.4124564f, 0.3575761f, 0.1804375f, 0, 0.2126729f, 0.7151522f, 0.0721750f, 0, 0.0193339f,
                            0.1191920f, 0.9503041f, 0, 0, 0, 0, 1);
    XMMATRIX x2s = XMMatrixInverse(nullptr, s2x);
    // Column-vector maths: M = x2s * fromLms * diag(Dlms / Slms) * toLms * s2x  (DirectXMath stores rows; M(r, c)).
    auto mulv = [](XMMATRIX matrixIn, XMFLOAT3 vector) {
        XMFLOAT4X4 stored;
        XMStoreFloat4x4(&stored, matrixIn);
        return XMFLOAT3{stored._11 * vector.x + stored._12 * vector.y + stored._13 * vector.z,
                        stored._21 * vector.x + stored._22 * vector.y + stored._23 * vector.z,
                        stored._31 * vector.x + stored._32 * vector.y + stored._33 * vector.z};
    };
    XMFLOAT3 sl = mulv(toLms, sourceWhite), dl = mulv(toLms, targetWhite);
    XMMATRIX scale = XMMatrixScaling(dl.x / sl.x, dl.y / sl.y, dl.z / sl.z);
    // left * right in column-vector maths.
    auto mm = [](XMMATRIX left, XMMATRIX right) {
        return XMMatrixMultiply(right, left);
    };
    XMFLOAT4X4 result;
    XMStoreFloat4x4(&result, mm(x2s, mm(fromLms, mm(scale, mm(toLms, s2x)))));
    float rows[9] = {result._11, result._12, result._13, result._21, result._22,
                     result._23, result._31, result._32, result._33};
    memcpy(matrix, rows, sizeof rows);
}
// The 17 constants of the tone mapping shader's per_material_constants, as the game fills them.
static void tone_constants(Project& project, XMFLOAT4 constants[17]) {
    for (int index = 0; index < 17; index++)
        constants[index] = {0, 0, 0, 0};

    // Tone curve, film grain, bloom tint, lens dirt, the shadow / highlight split.
    constants[0] = filmic(project);
    XMFLOAT4 bloomColor = envv(project, "bloom_color", {1, 1, 1, 1});
    float bloomIntensity = envf(project, "bloom_intensity", 0);
    constants[1] = {envf(project, "film_grain_intensity", 0), bloomColor.x * bloomIntensity,
                    bloomColor.y * bloomIntensity, bloomColor.z * bloomIntensity};
    constants[2] = {envf(project, "bloom_lens_dirt_intensity", 0), 0, envf(project, "shadows_max", 0.09f),
                    envf(project, "highlights_min", 0.5f)};

    // White balance: the matrix rows in 3..5, and a flag in 12.w.
    if (envb(project, "use_white_balance", false)) {
        float matrix[9];
        white_balance(envf(project, "white_balance_temperature", 6500), envf(project, "white_balance_tint", 0), matrix);
        constants[3] = {matrix[0], matrix[1], matrix[2], 0};
        constants[4] = {matrix[3], matrix[4], matrix[5], 0};
        constants[5] = {matrix[6], matrix[7], matrix[8], 0};
        constants[12].w = 1;
    }

    // Colour grading: each range's vectors (rgb times a w factor) multiplied by the global ones.
    if (envb(project, "use_color_grading", false)) {
        // An environment vector with default (1, 1, 1, defW).
        auto setting = [&project](const char* key, float defW) {
            return envv(project, key, {1, 1, 1, defW});
        };
        auto twice = [](XMFLOAT4 vector) {
            return XMFLOAT3{vector.x * 2 * vector.w, vector.y * 2 * vector.w, vector.z * 2 * vector.w};
        };  // saturation, gain
        auto half = [](XMFLOAT4 vector) {
            return XMFLOAT3{vector.x * (vector.w + 0.5f), vector.y * (vector.w + 0.5f), vector.z * (vector.w + 0.5f)};
        };  // contrast
        auto one = [](XMFLOAT4 vector) {
            return XMFLOAT3{vector.x * (vector.w + 1), vector.y * (vector.w + 1), vector.z * (vector.w + 1)};
        };  // gamma
        auto mul = [](XMFLOAT3 left, XMFLOAT3 right) {
            return XMFLOAT3{left.x * right.x, left.y * right.y, left.z * right.z};
        };
        auto inv = [](XMFLOAT3 vector) {
            return XMFLOAT3{1 / vector.x, 1 / vector.y, 1 / vector.z};
        };
        XMFLOAT3 gs = twice(setting("global_saturation", 0.5f)), gc = half(setting("global_contrast", 0.5f)),
                 gg = one(setting("global_gamma", 0)), gn = twice(setting("global_gain", 0.5f));
        float go = envf(project, "global_offset", 0);
        XMFLOAT3 ss = mul(gs, twice(setting("shadows_saturation", 0.5f))),
                 sc = mul(gc, half(setting("shadows_contrast", 0.5f)));
        XMFLOAT3 sg = inv(mul(gg, one(setting("shadows_gamma", 0)))),
                 sn = mul(gn, twice(setting("shadows_gain", 0.5f)));
        XMFLOAT3 ms = mul(gs, twice(setting("midtones_saturation", 0.5f))),
                 mc = mul(gc, half(setting("midtones_contrast", 0.5f)));
        XMFLOAT3 mg = inv(mul(gg, one(setting("midtones_gamma", 0)))),
                 mn = mul(gn, twice(setting("midtones_gain", 0.5f)));
        XMFLOAT3 hs = mul(gs, twice(setting("highlights_saturation", 0.5f))),
                 hc = mul(gc, half(setting("highlights_contrast", 0.5f)));
        XMFLOAT3 hg = inv(mul(gg, one(setting("highlights_gamma", 0)))),
                 hn = mul(gn, twice(setting("highlights_gain", 0.5f)));
        constants[3].w = ss.x;
        constants[4].w = ss.y;
        constants[5].w = ss.z;
        constants[6] = {sc.x, sc.y, sc.z, sg.x};
        constants[7] = {sn.x, sn.y, sn.z, sg.y};
        constants[8] = {go + envf(project, "shadows_offset", 0), go + envf(project, "midtones_offset", 0),
                        go + envf(project, "highlights_offset", 0), sg.z};
        constants[9] = {ms.x, ms.y, ms.z, mc.x};
        constants[10] = {mg.x, mg.y, mg.z, mc.y};
        constants[11] = {mn.x, mn.y, mn.z, mc.z};
        constants[12] = {hs.x, hs.y, hs.z, constants[12].w};
        constants[13] = {hc.x, hc.y, hc.z, 1};
        constants[14] = {hg.x, hg.y, hg.z, 0};
        constants[15] = {hn.x, hn.y, hn.z, 0};
    }
    constants[14].w = envf(project, "vignette_intensity", 0) * 10;
    constants[15].w = envf(project, "chromatic_aberration_intensity", 0);
}

// HLSL: a full-screen triangle vertex shader and the bloom pass (mean of mips 2-6 above the threshold, capped).
static const char* kGvShader = R"(
struct FullScreenOut {
    float4 pos : SV_Position;
    float2 texCoord : TEXCOORD;
};

// Full-screen triangle from the vertex index alone (no vertex buffer): vertices 0-2 cover the screen.
FullScreenOut vs_fs(uint vertexId : SV_VertexID) {
    float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    FullScreenOut output;
    output.pos = float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
    output.texCoord = corner;
    return output;
}

Texture2D tHdr : register(t0);
SamplerState sLinear : register(s0);

cbuffer Bloom : register(b0) {
    float4 bloomParams;   // x threshold (exposed), y max, z mip count
};

// Bloom: averages mips 2-6 of the HDR image, keeping only the part of each pixel above the threshold, capped.
float4 ps_bloom(FullScreenOut input) : SV_Target {
    float3 sum = 0;
    float count = 0;
    [unroll] for (int mip = 2; mip <= 6; mip++) {
        float3 color = tHdr.SampleLevel(sLinear, input.texCoord, mip).rgb;
        float luminance = max(dot(color, float3(0.2126, 0.7152, 0.0722)), 1e-5);
        // Scale the colour so only its brightness above the threshold remains.
        sum += color * saturate((luminance - bloomParams.x) / luminance);
        count += 1;
    }
    return float4(min(sum / count, bloomParams.y), 1);
}
)";
// The tone mapping shader for an sRGB target (the 3D view's): the hardware encodes on write, so the shader's own
// encoding is undone (the exact inverse of the hardware's, so the stored bytes stay the shader's).
static const char* kSrgbTarget = R"(
float4 main_srgb(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target {
    float4 color = main(position, texcoord);
    color.rgb = color.rgb <= 0.04045 ? color.rgb / 12.92 : pow((color.rgb + 0.055) / 1.055, 2.4);
    return color;
}
)";
// On failure sets renderer.gameView.error and returns nullptr.
ID3DBlob* gv_compile(Renderer& renderer, const std::string& src, const char* name, const char* entry,
                     const char* target, const D3D_SHADER_MACRO* defs) {
    ID3DBlob *code = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(src.data(), src.size(), name, defs, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                          &code, &err))) {
        renderer.gameView.error =
            std::string(name) + ": " +
            (err ? std::string((const char*)err->GetBufferPointer(), err->GetBufferSize()) : "compile failed");
        if (err)
            err->Release();
        return nullptr;
    }
    if (err)
        err->Release();
    return code;
}
// False (and renderer.gameView.error) on failure.
static bool gv_pixel_shader(Renderer& renderer, const std::string& src, const char* name, const char* entry,
                            const D3D_SHADER_MACRO* defs, ID3D11PixelShader** out) {
    ID3DBlob* blob = gv_compile(renderer, src, name, entry, "ps_5_0", defs);
    if (!blob)
        return false;
    renderer.dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, out);
    blob->Release();
    return true;
}
// The tone mapping shader's source: the repository's reconstruction of the game's own pass, else the copy compiled
// into the exe (a package). Empty when there is none.
static std::string tone_mapping_source(Settings& settings, fs::path& shaderPath) {
    shaderPath = settings.root / "tools" / "shaders" / "tone_mapping.hlsl";
    std::ifstream in(shaderPath, std::ios::binary);
    std::string src((std::istreambuf_iterator<char>(in)), {});
    if (src.empty())
        src = kEmbeddedToneMapping;
    return src;
}
// Once; false if a shader is missing or fails.
static bool gv_shaders(Settings& settings, Renderer& renderer) {
    if (renderer.gameView.tmSrgbPs)
        return true;
    if (!renderer.gameView.error.empty())
        return false;  // failed before: not again every frame

    ID3DBlob* blob = gv_compile(renderer, kGvShader, "gameview", "vs_fs", "vs_5_0", nullptr);
    if (!blob)
        return false;
    renderer.dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &renderer.gameView.vs);
    blob->Release();
    if (!gv_pixel_shader(renderer, kGvShader, "gameview", "ps_bloom", nullptr, &renderer.gameView.bloomPs))
        return false;

    // The tone mapping shader, for a plain target (the Game view window) and for an sRGB one (the 3D view).
    fs::path shaderPath;
    std::string src = tone_mapping_source(settings, shaderPath);
    if (src.empty()) {
        renderer.gameView.error = "no tone mapping shader (" + shaderPath.u8string() + ")";
        return false;
    }
    D3D_SHADER_MACRO defs[] = {{"BLOOM", "1"}, {"COLOR_GRADING", "1"}, {nullptr, nullptr}};
    if (!gv_pixel_shader(renderer, src, "tone_mapping", "main", defs, &renderer.gameView.tmPs) ||
        !gv_pixel_shader(renderer, src + kSrgbTarget, "tone_mapping", "main_srgb", defs, &renderer.gameView.tmSrgbPs))
        return false;
    renderer.gameView.source = "the game's tone mapping";

    auto cb = [&renderer](UINT byteSize, ID3D11Buffer** out) {
        D3D11_BUFFER_DESC desc{byteSize, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        renderer.dev->CreateBuffer(&desc, nullptr, out);
    };
    cb(16 * 9, &renderer.gameView.cbFrame);
    cb(16 * 17, &renderer.gameView.cbMat);
    cb(16, &renderer.gameView.cbBloom);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    renderer.dev->CreateSamplerState(&sd, &renderer.gameView.lin);
    D3D11_BLEND_DESC bl{};
    bl.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    renderer.dev->CreateBlendState(&bl, &renderer.gameView.rgbOnly);
    return true;
}
static void release_game_image(GameImage& image) {
    release(image.hdrRtv);
    release(image.hdrSrv);
    release(image.hdr);
    release(image.bloomRtv);
    release(image.bloomSrv);
    release(image.bloom);
    release(image.stage[0]);
    release(image.stage[1]);
}
// mips: a full mip chain (the HDR image). False when Direct3D could not make one of the three.
static bool color_target(const Renderer& renderer, int width, int height, DXGI_FORMAT format, bool mips,
                         ID3D11Texture2D** texture, ID3D11RenderTargetView** rtv, ID3D11ShaderResourceView** srv) {
    D3D11_TEXTURE2D_DESC desc{(UINT)width,
                              (UINT)height,
                              mips ? 0u : 1u,
                              1,
                              format,
                              {1, 0},
                              D3D11_USAGE_DEFAULT,
                              D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                              0,
                              mips ? (UINT)D3D11_RESOURCE_MISC_GENERATE_MIPS : 0u};
    if (FAILED(renderer.dev->CreateTexture2D(&desc, nullptr, texture)) ||
        FAILED(renderer.dev->CreateShaderResourceView(*texture, nullptr, srv)))
        return false;
    D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = format;
    viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    return SUCCEEDED(renderer.dev->CreateRenderTargetView(*texture, &viewDesc, rtv));
}
// Again only when the size changes; false when Direct3D could not make them (the image is then left empty).
static bool game_image_targets(const Renderer& renderer, GameImage& image, int width, int height) {
    if (image.width == width && image.height == height && image.hdr)
        return true;
    release_game_image(image);
    image.width = width;
    image.height = height;
    image.mips = 1;
    for (int mipSize = std::max(width, height); mipSize > 1; mipSize >>= 1)
        image.mips++;
    image.copies = 0;
    // Two 1 x 1 staging textures: the average brightness is read back one frame later.
    D3D11_TEXTURE2D_DESC sd{
        1, 1, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    bool made = color_target(renderer, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, true, &image.hdr, &image.hdrRtv,
                             &image.hdrSrv) &&
                color_target(renderer, std::max(1, width / 2), std::max(1, height / 2), DXGI_FORMAT_R16G16B16A16_FLOAT,
                             false, &image.bloom, &image.bloomRtv, &image.bloomSrv) &&
                SUCCEEDED(renderer.dev->CreateTexture2D(&sd, nullptr, &image.stage[0])) &&
                SUCCEEDED(renderer.dev->CreateTexture2D(&sd, nullptr, &image.stage[1]));
    if (!made)
        release_game_image(image);
    return made;
}
// The window's image, depth and final 8-bit picture (again only when the size changes); false when Direct3D could
// not make them.
static bool gv_targets(Renderer& renderer, int width, int height) {
    GameView& view = renderer.gameView;
    if (view.out && view.image.hdr && view.image.width == width && view.image.height == height)
        return true;
    release(view.outRtv);
    release(view.outSrv);
    release(view.out);
    release_scene_depth(view.depth);
    view.depth = create_scene_depth(renderer, (UINT)width, (UINT)height);
    bool made =
        game_image_targets(renderer, view.image, width, height) && view.depth.dsv &&
        color_target(renderer, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, false, &view.out, &view.outRtv, &view.outSrv);
    if (made) {
        view.error.clear();
        return true;
    }
    release(view.outRtv);
    release(view.outSrv);
    release(view.out);
    view.error =
        "could not make the game view's " + std::to_string(width) + " x " + std::to_string(height) + " targets";
    return false;
}
// The size the window asked for (wantWidth), with its targets made now: before the UI puts the picture into this
// frame's draw list, so the frame's gv_render never releases a picture that list still holds.
void gv_resize(Renderer& renderer) {
    GameView& view = renderer.gameView;
    if (!view.wantWidth)
        return;
    view.width = view.wantWidth;
    view.height = view.wantWidth * 9 / 16;
    view.wantWidth = 0;
    view.ok = gv_targets(renderer, view.width, view.height);
}
float half_to_float(uint16_t value) {
    return PackedVector::XMConvertHalfToFloat(value);
}
// Moves an image's exposure (EV) toward the game's: manual EV, or auto from the scene's average brightness inside
// [min, max] EV, minus the bias; avgExposed was rendered with multiplier mulUsed.
static void gv_exposure(Project& project, GameImage& image, float avgExposed, float mulUsed, float dt) {
    float target;
    if (!envb(project, "use_auto_exposure", true))
        target = envf(project, "manual_exposure_value", 10);
    else {
        float lum = std::max(avgExposed / std::max(mulUsed, 1e-12f), 1e-4f);
        float ev = log2f(lum * 8.f) - envf(project, "auto_exposure_bias", 0);  // EV100 = log2(L * 100 / 12.5)
        target =
            std::clamp(ev, envf(project, "min_auto_exposure_value", 6), envf(project, "max_auto_exposure_value", 14));
    }
    image.ev += (target - image.ev) * std::min(1.f, dt * 3);
}
static float exposure_multiplier(float ev, float scale) {
    return scale / (1.2f * exp2f(ev));
}

// The scene from the game view's camera into the HDR target, then the editor's camera back.
static void gv_scene(Editor& editor, Renderer& renderer, UiState& ui) {
    XMFLOAT3 pos;
    float yaw, pitch;
    gv_camera(renderer, pos, yaw, pitch);
    auto keep = renderer.cam;
    float keepFov = renderer.fovY;
    renderer.cam.pos = pos;
    renderer.cam.yaw = yaw;
    renderer.cam.pitch = pitch;
    renderer.fovY = 2 * atanf(tanf(XMConvertToRadians(gv_fov_h(editor.settings, renderer)) / 2) *
                              renderer.gameView.height / renderer.gameView.width);
    renderer.drawingGameView = renderer.gameLighting = true;
    renderer.gvExposureMul = exposure_multiplier(renderer.gameView.image.ev, renderer.gameView.exposureScale);
    renderer.gameSun = renderer.gameView.sun;
    render_scene(editor, renderer, ui, renderer.gameView.width, renderer.gameView.height,
                 renderer.gameView.image.hdrRtv, renderer.gameView.depth);
    renderer.drawingGameView = renderer.gameLighting = false;
    renderer.gameSun = 1;
    renderer.cam = keep;
    renderer.fovY = keepFov;
}

// Auto exposure: the 1x1 mip of the exposed scene, read one frame later (or now when blocking).
static void gv_read_exposure(Project& project, Renderer& renderer, GameImage& image, float dt, bool blocking) {
    ID3D11RenderTargetView* none = nullptr;
    renderer.ctx->OMSetRenderTargets(1, &none, nullptr);
    renderer.ctx->GenerateMips(image.hdrSrv);
    renderer.ctx->CopySubresourceRegion(image.stage[image.stageN], 0, 0, 0, 0, image.hdr, image.mips - 1, nullptr);
    image.copies++;
    ID3D11Texture2D* rd = image.stage[blocking ? image.stageN : image.stageN ^ 1];
    // The other staging texture holds a copy only from the second frame on: before that it is undefined.
    bool written = blocking || image.copies > 1;
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (written &&
        SUCCEEDED(renderer.ctx->Map(rd, 0, D3D11_MAP_READ, blocking ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) {
        uint16_t* halves = (uint16_t*)mapped.pData;
        float luminance = 0.2126f * half_to_float(halves[0]) + 0.7152f * half_to_float(halves[1]) +
                          0.0722f * half_to_float(halves[2]);
        renderer.ctx->Unmap(rd, 0);
        if (std::isfinite(luminance) && luminance > 0)
            gv_exposure(project, image, luminance, renderer.gvExposureMul, dt);
    }
    image.stageN ^= 1;
}

// Bloom: thresholded, blurred mips of the exposed scene.
static void gv_bloom(Project& project, const Renderer& renderer, const GameImage& image) {
    float bp[4] = {envf(project, "bloom_luminance_threshold", 1), 64, (float)image.mips,
                   0};  // shortcut: threshold in exposed units, the game's bloom filter not reconstructed
    D3D11_MAPPED_SUBRESOURCE mm;
    renderer.ctx->Map(renderer.gameView.cbBloom, 0, D3D11_MAP_WRITE_DISCARD, 0, &mm);
    memcpy(mm.pData, bp, 16);
    renderer.ctx->Unmap(renderer.gameView.cbBloom, 0);
    D3D11_VIEWPORT vb{0, 0, (float)std::max(1, image.width / 2), (float)std::max(1, image.height / 2), 0, 1};
    renderer.ctx->OMSetRenderTargets(1, &image.bloomRtv, nullptr);
    renderer.ctx->RSSetViewports(1, &vb);
    renderer.ctx->IASetInputLayout(nullptr);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->RSSetState(renderer.rsNone);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    renderer.ctx->VSSetShader(renderer.gameView.vs, nullptr, 0);
    renderer.ctx->PSSetShader(renderer.gameView.bloomPs, nullptr, 0);
    renderer.ctx->PSSetShaderResources(0, 1, &image.hdrSrv);
    renderer.ctx->PSSetSamplers(0, 1, &renderer.gameView.lin);
    renderer.ctx->PSSetConstantBuffers(0, 1, &renderer.gameView.cbBloom);
    renderer.ctx->Draw(3, 0);
}

// The tone mapping shader's frame and material constants (target size, time for the grain, gamma, uv scale; then the
// game's own).
static void tone_map_constants(Project& project, const Renderer& renderer, const GameImage& image) {
    float fr[36] = {(float)image.width, (float)image.height, 1.f / image.width, 1.f / image.height};
    memcpy(fr + 4, fr, 16);
    memcpy(fr + 8, fr, 16);
    fr[23] = (float)(render_milliseconds(renderer) % 100000) / 1000.f;
    fr[27] = 1.0f;  // time (grain), user gamma correction factor
    fr[34] = 1;
    fr[35] = 1;  // uv scale of the scene target
    D3D11_MAPPED_SUBRESOURCE mm;
    renderer.ctx->Map(renderer.gameView.cbFrame, 0, D3D11_MAP_WRITE_DISCARD, 0, &mm);
    memcpy(mm.pData, fr, sizeof fr);
    renderer.ctx->Unmap(renderer.gameView.cbFrame, 0);
    XMFLOAT4 tc[17];
    tone_constants(project, tc);
    renderer.ctx->Map(renderer.gameView.cbMat, 0, D3D11_MAP_WRITE_DISCARD, 0, &mm);
    memcpy(mm.pData, tc, sizeof tc);
    renderer.ctx->Unmap(renderer.gameView.cbMat, 0);
}
// srgb: an sRGB target (the 3D view's); else a plain one.
static void gv_tone_map(Project& project, const Renderer& renderer, const GameImage& image, ID3D11RenderTargetView* rtv,
                        bool srgb) {
    tone_map_constants(project, renderer, image);
    D3D11_VIEWPORT vo{0, 0, (float)image.width, (float)image.height, 0, 1};
    ID3D11ShaderResourceView* nul = nullptr;
    renderer.ctx->PSSetShaderResources(0, 1, &nul);
    renderer.ctx->OMSetRenderTargets(1, &rtv, nullptr);
    renderer.ctx->RSSetViewports(1, &vo);
    renderer.ctx->OMSetBlendState(renderer.gameView.rgbOnly, nullptr, 0xffffffff);
    renderer.ctx->PSSetShader(srgb ? renderer.gameView.tmSrgbPs : renderer.gameView.tmPs, nullptr, 0);
    ID3D11Buffer* b0 = renderer.gameView.cbFrame;
    renderer.ctx->PSSetConstantBuffers(0, 1, &b0);
    renderer.ctx->PSSetConstantBuffers(4, 1, &renderer.gameView.cbMat);
    ID3D11ShaderResourceView* srv[4] = {image.hdrSrv, nullptr, image.bloomSrv, nullptr};
    renderer.ctx->PSSetShaderResources(0, 4, srv);
    renderer.ctx->PSSetSamplers(0, 1, &renderer.gameView.lin);
    renderer.ctx->PSSetSamplers(5, 1, &renderer.gameView.lin);
    renderer.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* nul4[4] = {};
    renderer.ctx->PSSetShaderResources(0, 4, nul4);
    ID3D11RenderTargetView* none = nullptr;
    renderer.ctx->OMSetRenderTargets(1, &none, nullptr);
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
}

// blocking: read the average brightness now instead of one frame later.
void gv_render(Editor& editor, Renderer& renderer, UiState& ui, float dt, bool blocking) {
    renderer.gameView.ok = false;
    if (!editor.project.loaded || !gv_shaders(editor.settings, renderer) ||
        !gv_targets(renderer, renderer.gameView.width, renderer.gameView.height))
        return;
    atm_update(editor.project, editor.vfs, renderer);
    gv_scene(editor, renderer, ui);
    gv_read_exposure(editor.project, renderer, renderer.gameView.image, dt, blocking);
    gv_bloom(editor.project, renderer, renderer.gameView.image);
    float opaque[4] = {0, 0, 0, 1};
    renderer.ctx->ClearRenderTargetView(renderer.gameView.outRtv, opaque);
    gv_tone_map(editor.project, renderer, renderer.gameView.image, renderer.gameView.outRtv, false);
    renderer.gameView.ok = true;
}

// The 3D view draws with the game's look now: its mode is on and the view is a perspective one with lighting (not the
// map view, a height map, the unlit or debug views, nor the game view or a probe, which draw in game units already).
bool game_look_on(const Renderer& renderer) {
    return renderer.view.gameLook && !renderer.view.unlit && !renderer.view.debug && !renderer.top &&
           !renderer.heightPass && !renderer.drawingGameView;
}
// Starts a "Lit (game)" frame of the 3D view: the image's targets, the atmosphere, the exposure; returns the HDR target
// the scene draws into, or nullptr without the game's shaders or the targets (the view then draws as "Lit").
ID3D11RenderTargetView* game_look_begin(Editor& editor, Renderer& renderer, UINT width, UINT height) {
    if (!gv_shaders(editor.settings, renderer) ||
        !game_image_targets(renderer, renderer.viewImage, (int)width, (int)height))
        return nullptr;
    atm_update(editor.project, editor.vfs, renderer);
    if (!renderer.view.autoEv)
        renderer.viewImage.ev = renderer.view.ev;  // the Lighting panel's EV, in the game's units here
    renderer.gameLighting = true;
    renderer.gvExposureMul = exposure_multiplier(renderer.viewImage.ev, 1);
    return renderer.viewImage.hdrRtv;
}
// Moves the "Lit (game)" exposure to the scene just drawn into the image (the auto exposure read at once, the whole
// step taken) and exposes the next drawing with it: a headless run's measuring pass (nothing with a manual EV).
void game_look_measure(Editor& editor, Renderer& renderer) {
    if (!renderer.view.autoEv)
        return;
    gv_read_exposure(editor.project, renderer, renderer.viewImage, 1, true);
    renderer.gvExposureMul = exposure_multiplier(renderer.viewImage.ev, 1);
}
// Ends a "Lit (game)" frame: auto exposure (read now in headless runs, else one frame later), bloom and the game's tone
// mapping into the 3D view's sRGB target, which is then bound again with the scene's depth for the editor's lines.
void game_look_end(Editor& editor, Renderer& renderer, ID3D11RenderTargetView* rtv, const SceneDepth& depth) {
    renderer.gameLighting = false;
    bool headless = renderer.clockStopped;
    float dt = headless || !ImGui::GetCurrentContext() ? 1.f : ImGui::GetIO().DeltaTime;
    gv_read_exposure(editor.project, renderer, renderer.viewImage, dt, headless);
    if (renderer.view.autoEv)
        renderer.view.ev = renderer.viewImage.ev;
    gv_bloom(editor.project, renderer, renderer.viewImage);
    gv_tone_map(editor.project, renderer, renderer.viewImage, rtv, true);
    D3D11_VIEWPORT viewport{0, 0, (float)renderer.viewImage.width, (float)renderer.viewImage.height, 0, 1};
    renderer.ctx->OMSetRenderTargets(1, &rtv, depth.dsv);
    renderer.ctx->RSSetViewports(1, &viewport);
    ID3D11Buffer* frame = renderer.cbFrame;
    renderer.ctx->VSSetConstantBuffers(0, 1, &frame);
    renderer.ctx->PSSetConstantBuffers(0, 1, &frame);
}

// Draws the preview camera in the 3D view (when it is fixed): a frustum with the game view's field of view and a
// small roof marking up.
void gv_lines(Settings& settings, Renderer& renderer) {
    if (!renderer.gameView.shown || renderer.gameView.follow || !renderer.gameView.placed || renderer.drawingGameView)
        return;
    XMVECTOR forward =
        XMVectorSet(cosf(renderer.gameView.pitch) * sinf(renderer.gameView.yaw), sinf(renderer.gameView.pitch),
                    cosf(renderer.gameView.pitch) * cosf(renderer.gameView.yaw), 0);
    XMMATRIX view = XMMatrixLookToLH(XMLoadFloat3(&renderer.gameView.position), forward, XMVectorSet(0, 1, 0, 0)),
             cameraToWorld = XMMatrixInverse(nullptr, view);
    float th = tanf(XMConvertToRadians(gv_fov_h(settings, renderer)) / 2),
          tv = th * renderer.gameView.height / renderer.gameView.width, depth = 4;
    XMFLOAT3 origin = renderer.gameView.position, corners[4];
    for (int corner = 0; corner < 4; corner++)
        XMStoreFloat3(&corners[corner],
                      XMVector3TransformCoord(
                          XMVectorSet((corner & 1 ? 1 : -1) * depth * th, (corner & 2 ? 1 : -1) * depth * tv, depth, 1),
                          cameraToWorld));
    uint32_t col = rgba({1, 0.45f, 0.9f});
    for (int corner = 0; corner < 4; corner++)
        line(renderer, origin, corners[corner], col);
    line(renderer, corners[0], corners[1], col);
    line(renderer, corners[1], corners[3], col);
    line(renderer, corners[3], corners[2], col);
    line(renderer, corners[2], corners[0], col);
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3TransformCoord(XMVectorSet(0, depth * tv * 1.5f, depth, 1), cameraToWorld));
    line(renderer, corners[2], up, col);
    line(renderer, corners[3], up, col);
}

// The Game view window: camera mode, the rendered picture (its size follows the window) and the view settings.
void ui_gameview(Renderer& renderer, float screenWidth, float top) {
    if (!renderer.gameView.shown)
        return;
    ImGui::SetNextWindowPos({screenWidth - 420 - 680, top + 140}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(660), theme::px(470)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kGameViewTitle, &renderer.gameView.shown)) {
        ImGui::End();
        return;
    }
    if (ImGui::RadioButton("follow the editor view", renderer.gameView.follow))
        renderer.gameView.follow = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("preview camera", !renderer.gameView.follow)) {
        if (!renderer.gameView.placed)
            gv_place_here(renderer);
        renderer.gameView.follow = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Place at view (P)"))
        gv_place_here(renderer);
    ImGui::SameLine();
    if (ImGui::Button("Go there") && renderer.gameView.placed) {
        renderer.cam.pos = renderer.gameView.position;
        renderer.cam.yaw = renderer.gameView.yaw;
        renderer.cam.pitch = renderer.gameView.pitch;
    }
    if (!renderer.gameView.error.empty())
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s", renderer.gameView.error.c_str());
    if (renderer.gameView.ok) {
        float aw = ImGui::GetContentRegionAvail().x,
              ah = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2;
        float zoom = std::min(aw / renderer.gameView.width, ah / renderer.gameView.height);
        if (zoom <= 0)
            zoom = aw / renderer.gameView.width;
        ImGui::Image((ImTextureID)renderer.gameView.outSrv,
                     {renderer.gameView.width * zoom, renderer.gameView.height * zoom});
        // The window's size picks the render size (16:9, at most 1280 wide).
        int want = std::clamp((int)aw & ~7, 320, 1280);
        if (abs(want - renderer.gameView.width) > 32)
            renderer.gameView.wantWidth = want;  // applied before the next ui()
    }
    if (ImGui::Checkbox("foliage (G)", &renderer.view.foliage))
        renderer.shadowDirty = true;
    ImGui::SameLine();
    ImGui::TextDisabled("EV %.2f  |  %s", renderer.gameView.image.ev, renderer.gameView.source.c_str());
    ImGui::SetNextItemWidth(theme::px(90));
    ImGui::DragFloat("fov (horizontal)", &renderer.gameView.fovH, 0.5f, 30, 150, "%.1f deg");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(70));
    ImGui::DragFloat("sun", &renderer.gameView.sun, 0.05f, 0, 50, "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(70));
    ImGui::DragFloat("exposure scale", &renderer.gameView.exposureScale, 0.01f, 0.01f, 100, "%.2f");
    ImGui::End();
}
