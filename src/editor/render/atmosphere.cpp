// The game's sky for the game view: its atmosphere precompute run with its own shaders, then its sky_dome.ps.
#include "render/atmosphere.h"
#include "core/nodes.h"
#include "project/project.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"
#include "game/atmo_tables.h"

constexpr int ATM_TW = 256, ATM_TH = 64;  // transmittance / scattering table size

// A game shader file is a header followed by DXBC bytecode; nullptr if missing.
static ID3D11PixelShader* game_ps(const Vfs& vfs, const Renderer& renderer, const std::string& path) {
    std::vector<uint8_t> fileBytes;
    if (!vfs.read(path, fileBytes))
        return nullptr;
    for (size_t start = 0; start + 4 <= fileBytes.size(); start++)
        if (!memcmp(fileBytes.data() + start, "DXBC", 4)) {
            ID3D11PixelShader* ps = nullptr;
            renderer.dev->CreatePixelShader(fileBytes.data() + start, fileBytes.size() - start, nullptr, &ps);
            return ps;
        }
    return nullptr;
}
static void atm_tex(Renderer& renderer, AtmTex& target, int width, int height) {
    target.width = width;
    target.height = height;
    D3D11_TEXTURE2D_DESC td{(UINT)width,
                            (UINT)height,
                            1,
                            1,
                            DXGI_FORMAT_R32G32B32A32_FLOAT,
                            {1, 0},
                            D3D11_USAGE_DEFAULT,
                            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                            0,
                            0};
    renderer.dev->CreateTexture2D(&td, nullptr, &target.tex);
    renderer.dev->CreateRenderTargetView(target.tex, nullptr, &target.rtv);
    renderer.dev->CreateShaderResourceView(target.tex, nullptr, &target.srv);
}
// Linear interpolation in a 48-entry table over 360..830 nm in 10 nm steps, clamped at the ends.
static double atm_interp(const double* table, double wavelength) {
    double position = (wavelength - 360) / 10;
    if (position <= 0)
        return table[0];
    if (position >= 47)
        return table[47];
    int index = (int)position;
    double frac = position - index;
    return (1 - frac) * table[index] + frac * table[index + 1];
}
// CIE colour matching column `column` (1 x, 2 y, 3 z) at the wavelength: 5 nm steps, 0 outside (360, 830).
static double atm_cie(double wavelength, int column) {
    if (!(wavelength > 360 && wavelength < 830))
        return 0;
    double position = (wavelength - 360) / 5;
    int index = (int)floor(position);
    double frac = position - index;
    return (1 - frac) * kCie[index * 4 + column] + frac * kCie[(index + 1) * 4 + column];
}
// How much one wavelength adds to an sRGB channel: colour matching x the XYZ -> sRGB row, times the step.
static float atm_lum(double wavelength, double step, int channel) {
    return (float)((atm_cie(wavelength, 1) * kXyzToSrgb[channel * 3] +
                    atm_cie(wavelength, 2) * kXyzToSrgb[channel * 3 + 1] +
                    atm_cie(wavelength, 3) * kXyzToSrgb[channel * 3 + 2]) *
                   step);
}
// The 28 floats m_params_0..6 of the precompute shaders for 3 wavelengths.
// matrix false = the display group (zero luminance matrix); order = the scattering order being computed.
static void atm_constants(Project& project, Renderer& renderer, float params[28], const double wavelengths[3],
                          bool matrix, int order) {
    // Rayleigh falls off with wavelength^-4.
    float dens = std::max(envf(project, "air_density", 1), 0.01f),
          turb = std::max(envf(project, "air_turbidity", 1), 0.01f);
    float sunIntensity = envf(project, "sun_intensity_r2", 1),
          radius = 0.004625f * envf(project, "sun_disk_radius_scale", 1);
    double mieExt = turb * 2e-6 * 1000, mieScat = 0.9 * mieExt, ray[48], ozo[48];
    for (int entry = 0; entry < 48; entry++) {
        double wavelength = 360 + 10 * entry;
        ray[entry] = 1241090.0 * pow(wavelength, -4.0);
        ozo[entry] = kOzoneCrossSection[entry] * 5.374e18;
    }
    XMFLOAT3 lightDir = sun_dir(project, renderer);
    lightDir = {-lightDir.x, -lightDir.y, -lightDir.z};  // the light's travel direction

    for (int slot = 0; slot < 3; slot++) {
        params[slot] = (float)(atm_interp(kSolarIrradiance, wavelengths[slot]) * sunIntensity);
        params[4 + slot] = (float)(atm_interp(ray, wavelengths[slot]) * 1000 * dens);
        params[8 + slot] = (float)(atm_interp(ozo, wavelengths[slot]) * 1000);
    }
    params[3] = (float)order;
    params[7] = radius;
    params[11] = (float)mieScat;
    params[12] = lightDir.x;
    params[13] = lightDir.y;
    params[14] = lightDir.z;
    params[15] = (float)mieExt;

    // The matrix that turns the 3 wavelengths into sRGB luminance.
    for (int index = 16; index < 28; index++)
        params[index] = 0;
    if (matrix)
        for (int slot = 0; slot < 3; slot++)
            for (int channel = 0; channel < 3; channel++)
                params[16 + slot * 4 + channel] = atm_lum(wavelengths[slot], 470.0 / 15, channel);
}
static void atm_set_constants(const Renderer& renderer, const float params[28]) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.atmosphere.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, params, 112);
    renderer.ctx->Unmap(renderer.atmosphere.cb, 0);
}
// Outputs are cleared first except `accum`, which adds up across wavelength groups (as the game's blending does).
static void atm_pass(Renderer& renderer, int shader, std::initializer_list<AtmTex*> out,
                     std::initializer_list<AtmTex*> in, AtmTex* accum = nullptr) {
    ID3D11RenderTargetView* targets[4] = {};
    int targetCount = 0;
    float zero[4] = {};
    for (AtmTex* target : out) {
        if (target != accum)
            renderer.ctx->ClearRenderTargetView(target->rtv, zero);
        targets[targetCount++] = target->rtv;
    }
    ID3D11ShaderResourceView* inputs[5] = {};
    int inputCount = 0;
    for (AtmTex* input : in)
        inputs[inputCount++] = input->srv;
    D3D11_VIEWPORT vp{0, 0, (float)(*out.begin())->width, (float)(*out.begin())->height, 0, 1};
    renderer.ctx->OMSetRenderTargets(targetCount, targets, nullptr);
    renderer.ctx->RSSetViewports(1, &vp);
    renderer.ctx->PSSetShader(renderer.atmosphere.ps[shader], nullptr, 0);
    renderer.ctx->PSSetShaderResources(0, inputCount, inputs);

    // Unbind everything so the next pass can read what this one wrote.
    renderer.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* noInputs[5] = {};
    renderer.ctx->PSSetShaderResources(0, 5, noInputs);
    ID3D11RenderTargetView* noTargets[4] = {};
    renderer.ctx->OMSetRenderTargets(4, noTargets, nullptr);
}
// Once; false if something is missing.
static bool atm_init(const Vfs& vfs, Renderer& renderer) {
    if (renderer.atmosphere.tried)
        return renderer.atmosphere.ps[ATM_SKY] != nullptr;
    renderer.atmosphere.tried = true;

    const char* names[ATM_N] = {"calculate_atmospheric_transmittance.ps/1",
                                "calculate_direct_irradiance.ps/1",
                                "calculate_single_scattering.ps/10",
                                "calculate_scattering_density.ps/1",
                                "calculate_indirect_irradiance.ps/1",
                                "calculate_multiple_scattering.ps/1",
                                "sky_dome.ps/0000"};
    for (int shaderIndex = 0; shaderIndex < ATM_N; shaderIndex++)
        if (!(renderer.atmosphere.ps[shaderIndex] =
                  game_ps(vfs, renderer, std::string("shaders/") + names[shaderIndex]))) {
            renderer.gameView.error = std::string("game shader ") + names[shaderIndex] + " not found";
            renderer.atmosphere.ps[ATM_SKY] = nullptr;
            return false;
        }
    const char* variantNames[4] = {"0000", "0010", "0100", "0110"};
    for (int variant = 0; variant < 4; variant++)
        renderer.atmosphere.skyVar[variant] =
            game_ps(vfs, renderer, std::string("shaders/sky_dome.ps/") + variantNames[variant]);

    // Our own sky vertex shader: the game's sky_dome.vs gives the pixel shader TEXCOORD1 = the direction from the
    // camera; this one builds the game's sky dome from SV_VertexID: 16 segments x 9 rings, plus one ring below
    // the horizon (v stays 1).
    static const char* vs = R"(cbuffer Camera : register(b0) {
            float4x4 viewProj;
        };
        struct SkyOut {
            float4 pos : SV_Position;
            float2 texCoord : TEXCOORD0;
            float3 dir : TEXCOORD1;
        };
        // 6 vertices (two triangles) per quad, 16 quads around, 9 + 1 rings down.
        SkyOut main(uint vertexId : SV_VertexID) {
            uint quad = vertexId / 6;
            uint cornerIndex = vertexId % 6;
            uint segment = quad % 16;
            uint ring = quad / 16;
            uint2 corner[6] = { uint2(0, 0), uint2(1, 0), uint2(0, 1),
                                uint2(1, 0), uint2(1, 1), uint2(0, 1) };
            // u: azimuth / 2 pi; v: zenith angle / 90 degrees (1 at the horizon, past it in the last ring).
            float azimuthU = (segment + corner[cornerIndex].x) / 16.0;
            float zenithV = (ring + corner[cornerIndex].y) / 9.0;
            float zenithAngle = zenithV * 1.5707963;
            float azimuth = azimuthU * 6.2831853;
            SkyOut output;
            output.dir = float3(cos(azimuth) * sin(zenithAngle), cos(zenithAngle),
                                sin(azimuth) * sin(zenithAngle));
            output.texCoord = float2(azimuthU, min(zenithV, 1));
            // Direction only (w = 0): the dome follows the camera; depth just short of the far plane.
            output.pos = mul(float4(output.dir, 0), viewProj);
            output.pos.z = output.pos.w * 0.99999;
            return output;
        })";
    ID3DBlob* blob = gv_compile(renderer, vs, "sky_vs", "main", "vs_5_0", nullptr);
    if (!blob) {
        renderer.atmosphere.ps[ATM_SKY] = nullptr;
        return false;
    }
    renderer.dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                                     &renderer.atmosphere.skyVs);
    blob->Release();

    // irradiance is 64 x 16; the staging copy reads the transmittance on the CPU.
    atm_tex(renderer, renderer.atmosphere.transmittance, ATM_TW, ATM_TH);
    atm_tex(renderer, renderer.atmosphere.irradiance, 64, 16);
    atm_tex(renderer, renderer.atmosphere.rayleigh, ATM_TW, ATM_TH);
    atm_tex(renderer, renderer.atmosphere.mie, ATM_TW, ATM_TH);
    atm_tex(renderer, renderer.atmosphere.density, ATM_TW, ATM_TH);
    atm_tex(renderer, renderer.atmosphere.scattering, ATM_TW, ATM_TH);
    D3D11_TEXTURE2D_DESC td{
        ATM_TW, ATM_TH, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    renderer.dev->CreateTexture2D(&td, nullptr, &renderer.atmosphere.transmittanceStaging);

    auto cb = [&renderer](UINT size, ID3D11Buffer** buffer) {
        D3D11_BUFFER_DESC desc{size, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        renderer.dev->CreateBuffer(&desc, nullptr, buffer);
    };
    cb(112, &renderer.atmosphere.cb);
    cb(17 * 16, &renderer.atmosphere.skyCb[0]);
    cb(7 * 16, &renderer.atmosphere.skyCb[1]);
    D3D11_BLEND_DESC blend{};
    blend.IndependentBlendEnable = FALSE;
    auto& target = blend.RenderTarget[0];
    target.BlendEnable = TRUE;
    target.SrcBlend = target.DestBlend = target.SrcBlendAlpha = target.DestBlendAlpha = D3D11_BLEND_ONE;
    target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    renderer.dev->CreateBlendState(&blend, &renderer.atmosphere.add);
    return true;
}
// Runs the precompute again when a setting it depends on changed, as the game's atmosphere stage does.
void atm_update(Project& project, const Vfs& vfs, Renderer& renderer) {
    float key[6] = {envf(project, "air_density", 1),      envf(project, "air_turbidity", 1),
                    envf(project, "sun_intensity_r2", 1), envf(project, "sun_elevation", 45),
                    envf(project, "sun_azimuth", 0),      envf(project, "sun_disk_radius_scale", 1)};
    if (!memcmp(key, renderer.atmosphere.key, sizeof key) && !renderer.atmosphere.transmittanceTexels.empty())
        return;
    if (!atm_init(vfs, renderer))
        return;
    memcpy(renderer.atmosphere.key, key, sizeof key);

    renderer.ctx->IASetInputLayout(nullptr);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->RSSetState(renderer.rsNone);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    renderer.ctx->OMSetBlendState(renderer.atmosphere.add, nullptr, 0xffffffff);
    renderer.ctx->VSSetShader(renderer.gameView.vs, nullptr, 0);
    renderer.ctx->PSSetConstantBuffers(4, 1, &renderer.atmosphere.cb);
    renderer.ctx->PSSetSamplers(5, 1, &renderer.gameView.lin);
    float zero[4] = {}, params[28];
    renderer.ctx->ClearRenderTargetView(renderer.atmosphere.scattering.rtv, zero);

    // 15 wavelengths in 5 groups of 3: 360 + (3 x group + 0.5 / 1.5 / 2.5) x 470 / 15 nm. Each group adds its
    // single scattering and scattering orders 2..4 to the scattering table.
    for (int group = 0; group < 5; group++) {
        double wavelengths[3];
        for (int slot = 0; slot < 3; slot++)
            wavelengths[slot] = 360 + (3 * group + 0.5 + slot) * 470.0 / 15;
        atm_constants(project, renderer, params, wavelengths, true, 1);
        atm_set_constants(renderer, params);
        atm_pass(renderer, ATM_T, {&renderer.atmosphere.transmittance}, {});
        atm_pass(renderer, ATM_DIRR, {&renderer.atmosphere.irradiance}, {&renderer.atmosphere.transmittance});
        atm_pass(renderer, ATM_SS,
                 {&renderer.atmosphere.rayleigh, &renderer.atmosphere.mie, &renderer.atmosphere.scattering},
                 {&renderer.atmosphere.transmittance}, &renderer.atmosphere.scattering);
        for (int order = 2; order <= 4; order++) {
            atm_constants(project, renderer, params, wavelengths, true, order);
            atm_set_constants(renderer, params);
            atm_pass(renderer, ATM_DEN, {&renderer.atmosphere.density},
                     {&renderer.atmosphere.transmittance, &renderer.atmosphere.rayleigh, &renderer.atmosphere.mie,
                      &renderer.atmosphere.rayleigh, &renderer.atmosphere.irradiance});
            atm_constants(project, renderer, params, wavelengths, true, order - 1);
            atm_set_constants(renderer, params);
            atm_pass(renderer, ATM_IIRR, {&renderer.atmosphere.irradiance},
                     {&renderer.atmosphere.rayleigh, &renderer.atmosphere.mie, &renderer.atmosphere.rayleigh});
            atm_pass(renderer, ATM_MS, {&renderer.atmosphere.rayleigh, &renderer.atmosphere.scattering},
                     {&renderer.atmosphere.density}, &renderer.atmosphere.scattering);
        }
    }

    // The display group: the transmittance table that the sky and the sun read.
    const double disp[3] = {680, 550, 440};
    atm_constants(project, renderer, params, disp, false, 1);
    atm_set_constants(renderer, params);
    atm_pass(renderer, ATM_T, {&renderer.atmosphere.transmittance}, {});
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);

    // atm_sun_transmittance reads it on the CPU.
    renderer.ctx->CopyResource(renderer.atmosphere.transmittanceStaging, renderer.atmosphere.transmittance.tex);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(renderer.ctx->Map(renderer.atmosphere.transmittanceStaging, 0, D3D11_MAP_READ, 0, &mapped))) {
        renderer.atmosphere.transmittanceTexels.resize(ATM_TW * ATM_TH * 4);
        for (int row = 0; row < ATM_TH; row++)
            memcpy(&renderer.atmosphere.transmittanceTexels[row * ATM_TW * 4],
                   (uint8_t*)mapped.pData + row * mapped.RowPitch, ATM_TW * 16);
        renderer.ctx->Unmap(renderer.atmosphere.transmittanceStaging, 0);
    }
}
static float atm_frac(float value) {
    return value - floorf(value);
}
// Draws the game's sky behind everything; the variant follows use_stratosphere / use_sky_clouds.
// Pixel shader constants cb4:
//   [0] sky_tint x sky_intensity; [1] (1 / (pi r^2), cos r, air_density, r) with r = the sun disk radius;
//   [2] (sun_tint x sun_intensity_r2, clouds_opacity_power); [3] (clouds_tint, clouds_scattering_coefficent);
//   [4] (clouds_opacity, stratosphere_opacity / exposure, clouds rotation, stratosphere rotation), a rotation being
//       rounds_per_minute / 60 x t + rotation / 360;
//   [5] (light travel direction, clouds_mie_phase_function_g); [6] (exposure, cos 2r).
// The stratosphere ends up at opacity x texture in exposed units (independent of the exposure); clouds are lit
// through the transmittance table.
bool atm_sky(Project& project, Vfs& vfs, Renderer& renderer, const XMFLOAT4X4& viewProj, XMFLOAT3 cam, float exposure) {
    if (renderer.atmosphere.transmittanceTexels.empty() || !renderer.atmosphere.ps[ATM_SKY])
        return false;

    ID3D11ShaderResourceView *clouds = nullptr, *strato = nullptr;
    bc::Node* envNode = env_node(project);
    if (envb(project, "use_sky_clouds", false) && envNode && envNode->child("sky_clouds_texture"))
        clouds = texture(vfs, renderer, envNode->child("sky_clouds_texture")->text(), true);
    if (envb(project, "use_stratosphere", false) && envNode && envNode->child("stratosphere_texture"))
        strato = texture(vfs, renderer, envNode->child("stratosphere_texture")->text(), true);
    ID3D11PixelShader* ps = renderer.atmosphere.skyVar[(clouds ? 2 : 0) + (strato ? 1 : 0)];
    if (!ps)
        ps = renderer.atmosphere.ps[ATM_SKY];
    {
        static const char* vn[4] = {"0000", "0010", "0100", "0110"};
        int variant = (clouds ? 2 : 0) + (strato ? 1 : 0);
        renderer.atmosphere.skyInfo = std::string(" sky: variant ") + vn[variant] +
                                      (renderer.atmosphere.skyVar[variant] ? "" : " (missing)") + " clouds " +
                                      (clouds ? "on" : "off") + " stratosphere " + (strato ? "on" : "off") +
                                      " use_stratosphere=" + (envb(project, "use_stratosphere", false) ? "1" : "0");
    }

    XMFLOAT4X4 vp;
    XMStoreFloat4x4(&vp, XMMatrixTranspose(XMLoadFloat4x4(&viewProj)));
    XMFLOAT4 cam1[17] = {};
    cam1[16] = {cam.x, cam.y, cam.z, 1};
    float sunRadius = 0.004625f * envf(project, "sun_disk_radius_scale", 1) * renderer.skyDiskScale,
          skyIntensity = envf(project, "sky_intensity", 1), sunIntensity = envf(project, "sun_intensity_r2", 1);
    XMFLOAT4 skyTint = envv(project, "sky_tint", {1, 1, 1, 1}), sunTint = envv(project, "sun_tint", {1, 1, 1, 1}),
             cloudsTint = envv(project, "clouds_tint", {1, 1, 1, 1});
    gamma3(&skyTint.x);
    gamma3(&cloudsTint.x);
    XMFLOAT3 sunDirection = sun_dir(project, renderer);
    bool sun = envb(project, "use_sun", true);
    float minutes = render_milliseconds(renderer) / 60000.f;
    float crot = atm_frac(envf(project, "clouds_rounds_per_minute", 0) * minutes +
                          envf(project, "sky_clouds_rotation", 0) / 360);
    float srot = atm_frac(envf(project, "stratosphere_rounds_per_minute", 0) * minutes +
                          envf(project, "stratosphere_rotation", 0) / 360);
    XMFLOAT4 mat[7] = {
        {skyTint.x * skyIntensity, skyTint.y * skyIntensity, skyTint.z * skyIntensity, 0},
        {1 / (XM_PI * sunRadius * sunRadius), cosf(sunRadius), std::max(envf(project, "air_density", 1), 0.01f),
         sunRadius},
        {sun ? sunTint.x * sunIntensity : 0, sun ? sunTint.y * sunIntensity : 0, sun ? sunTint.z * sunIntensity : 0,
         envf(project, "clouds_opacity_power", 1)},
        {cloudsTint.x, cloudsTint.y, cloudsTint.z, envf(project, "clouds_scattering_coefficent", 0.5f)},
        {envf(project, "clouds_opacity", 1), envf(project, "stratosphere_opacity", 1) / std::max(exposure, 1e-12f),
         crot, srot},
        {-sunDirection.x, -sunDirection.y, -sunDirection.z, envf(project, "clouds_mie_phase_function_g", 0.75f)},
        {exposure, cosf(2 * sunRadius), 0, 0}};

    // cb1 slot 16: the camera position.
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(renderer.atmosphere.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, &vp, sizeof vp);
    renderer.ctx->Unmap(renderer.atmosphere.cb, 0);  // reused as the VS's buffer
    renderer.ctx->Map(renderer.atmosphere.skyCb[0], 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, cam1, sizeof cam1);
    renderer.ctx->Unmap(renderer.atmosphere.skyCb[0], 0);
    renderer.ctx->Map(renderer.atmosphere.skyCb[1], 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, mat, sizeof mat);
    renderer.ctx->Unmap(renderer.atmosphere.skyCb[1], 0);

    // 16 segments x 10 rings, 6 vertices each.
    renderer.ctx->VSSetShader(renderer.atmosphere.skyVs, nullptr, 0);
    renderer.ctx->VSSetConstantBuffers(0, 1, &renderer.atmosphere.cb);
    renderer.ctx->PSSetShader(ps, nullptr, 0);
    renderer.ctx->PSSetConstantBuffers(1, 1, &renderer.atmosphere.skyCb[0]);
    renderer.ctx->PSSetConstantBuffers(4, 1, &renderer.atmosphere.skyCb[1]);
    ID3D11ShaderResourceView* resources[5] = {renderer.atmosphere.transmittance.srv, renderer.atmosphere.scattering.srv,
                                              nullptr, clouds, strato};
    renderer.ctx->PSSetShaderResources(0, 5, resources);
    renderer.ctx->PSSetSamplers(5, 1, &renderer.gameView.lin);
    renderer.ctx->PSSetSamplers(0, 1, &renderer.sWrap);
    renderer.ctx->Draw(16 * 10 * 6, 0);
    ID3D11ShaderResourceView* noResources[5] = {};
    renderer.ctx->PSSetShaderResources(0, 5, noResources);
    // t4 = the scattering table for the aerial perspective
    renderer.ctx->PSSetShaderResources(4, 1, &renderer.atmosphere.scattering.srv);
    return true;
}
// The sun's transmittance T(r, mu_s) at the camera height, as sun_lighting.ps reads it: Bruneton's table mapping
// with the game's constants, filtered bilinearly like the sampler. False if not ready.
bool atm_sun_transmittance(Project& project, Renderer& renderer, float camY, float out[3]) {
    if (renderer.atmosphere.transmittanceTexels.empty())
        return false;

    // Table coordinates (kilometres; ground radius 6360, top of the atmosphere 6420).
    XMFLOAT3 sunDirection = sun_dir(project, renderer);  // toward the sun: mu_s = sunDirection.y
    float height = std::max(camY * 0.001f, 0.001f), radius = 6360 + height,
          rho = sqrtf(height * height + 12720 * height), mu = sunDirection.y;
    float distance = std::max(0.f, -radius * mu + sqrtf(std::max(radius * radius * (mu * mu - 1) + 41216400.f, 0.f)));
    float dmin = 6420 - radius, dmax = rho + 875.671143f, xm = (distance - dmin) / (dmax - dmin);
    float texU = (xm * 0.996094f + 0.001953f) * ATM_TW - 0.5f, texV = (rho * 0.001124f + 0.007812f) * ATM_TH - 0.5f;

    int x0 = std::clamp((int)floorf(texU), 0, ATM_TW - 1), y0 = std::clamp((int)floorf(texV), 0, ATM_TH - 1);
    int x1 = std::min(x0 + 1, ATM_TW - 1), y1 = std::min(y0 + 1, ATM_TH - 1);
    float fx = std::clamp(texU - x0, 0.f, 1.f), fy = std::clamp(texV - y0, 0.f, 1.f);
    for (int channel = 0; channel < 3; channel++) {
        auto at = [&](int column, int row) {
            return renderer.atmosphere.transmittanceTexels[(row * ATM_TW + column) * 4 + channel];
        };
        out[channel] =
            (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
    }
    return true;
}
// A debug line for --shot: a few texels of the scattering table (sky half / ground half, lowest altitude) and the
// map's sky, cloud, fog and translucency settings.
std::string atm_debug(Project& project, const Renderer& renderer) {
    if (!renderer.atmosphere.scattering.tex)
        return "";

    D3D11_TEXTURE2D_DESC td;
    renderer.atmosphere.scattering.tex->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    renderer.dev->CreateTexture2D(&td, nullptr, &staging);
    renderer.ctx->CopyResource(staging, renderer.atmosphere.scattering.tex);
    std::string report;
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(renderer.ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        for (int texel : {64, 130, 160, 200, 250}) {
            float* texelValue = (float*)((uint8_t*)mapped.pData) + texel * 4;
            char text[96];
            snprintf(text, sizeof text, " sc[%d]=%g,%g,%g,%g", texel, texelValue[0], texelValue[1], texelValue[2],
                     texelValue[3]);
            report += text;
        }
        renderer.ctx->Unmap(staging, 0);
    }

    XMFLOAT4 tint = envv(project, "sky_tint", {-1, -1, -1, -1});
    char text[160];
    snprintf(text, sizeof text, " sky_int=%g tint=%g,%g,%g,%g sun_int=%g density=%g turb=%g",
             envf(project, "sky_intensity", -1), tint.x, tint.y, tint.z, tint.w, envf(project, "sun_intensity_r2", -1),
             envf(project, "air_density", -1), envf(project, "air_turbidity", -1));
    report += text;
    snprintf(text, sizeof text, " clouds: use_shadows=%d opacity=%g power=%g altitude=%g use_sky=%d rot=%g",
             envb(project, "use_cloud_shadows", false) ? 1 : 0, envf(project, "cloud_shadow_opacity", -1),
             envf(project, "cloud_shadow_opacity_power", -1), envf(project, "cloud_altitude", -1),
             envb(project, "use_sky_clouds", false) ? 1 : 0, envf(project, "sky_clouds_rotation", -1));
    report += text;
    XMFLOAT4 ft = envv(project, "fog_tint", {-1, -1, -1, -1});
    snprintf(text, sizeof text, " fog: density=%g base=%g falloff=%g start=%g shadowdist=%g g=%g tint=%g,%g,%g",
             envf(project, "fog_density", -1), envf(project, "fog_base_height", -1),
             envf(project, "fog_falloff_height", -1), envf(project, "fog_start_distance", -1),
             envf(project, "fog_shadow_distance", -1), envf(project, "fog_mie_phase_function_g", -1), ft.x, ft.y, ft.z);
    report += text;
    snprintf(text, sizeof text, " transl: dir_scale=%g amb=%g distort=%g power=%g",
             envf(project, "translucency_dir_scale", -1), envf(project, "translucency_amb_scale", -1),
             envf(project, "translucency_normal_distortion", -1), envf(project, "translucency_dir_power", -1));
    report += text;
    report += " tex=" + (env_node(project) && env_node(project)->child("sky_clouds_texture")
                             ? env_node(project)->child("sky_clouds_texture")->text()
                             : std::string("-"));
    staging->Release();
    return report + renderer.atmosphere.skyInfo;
}
// For the editor's game-view shader: t4, linear clamp at s2 (its aerial perspective).
bool atm_bind_scattering(const Renderer& renderer) {
    if (renderer.atmosphere.transmittanceTexels.empty() || !renderer.atmosphere.scattering.srv)
        return false;
    renderer.ctx->PSSetShaderResources(4, 1, &renderer.atmosphere.scattering.srv);
    renderer.ctx->PSSetSamplers(2, 1, &renderer.gameView.lin);
    return true;
}
