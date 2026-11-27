// The game's sky for the game view, rebuilt from its own atmosphere precompute.
#pragma once
#include "core/common.h"

struct AtmTex {
    ID3D11Texture2D* tex = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0, height = 0;
};
// The precompute's pixel shaders in pass order, then the sky shader.
enum {
    ATM_T,
    ATM_DIRR,
    ATM_SS,
    ATM_DEN,
    ATM_IIRR,
    ATM_MS,
    ATM_SKY,
    ATM_N
};

struct Atmosphere {
    // rayleigh doubles as delta multiple scattering; density is the scattering density.
    AtmTex transmittance, irradiance, rayleigh, mie, density, scattering;
    ID3D11PixelShader* ps[ATM_N] = {};
    // skyVar by skyInfo: 0000, 0010 stratosphere, 0100 clouds, 0110 both.
    ID3D11VertexShader* skyVs = nullptr;
    ID3D11PixelShader* skyVar[4] = {};
    std::string skyInfo;
    ID3D11Texture2D* transmittanceStaging = nullptr;
    std::vector<float> transmittanceTexels;
    ID3D11Buffer *cb = nullptr, *skyCb[2] = {};
    ID3D11BlendState* add = nullptr;
    // key: the settings of the last precompute.
    float key[6] = {-1};
    bool tried = false;
};

std::string atm_debug(Project& project, const Renderer& renderer);
bool atm_sun_transmittance(Project& project, Renderer& renderer, float camY, float out[3]);
bool atm_bind_scattering(const Renderer& renderer);
bool atm_sky(Project& project, Vfs& vfs, Renderer& renderer, const XMFLOAT4X4& viewProj, XMFLOAT3 cam, float exposure);
void atm_update(Project& project, const Vfs& vfs, Renderer& renderer);
