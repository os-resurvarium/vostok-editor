// The game's final image pipeline: the Game view window and the 3D view's "Lit (game)" mode.
#pragma once
#include "core/common.h"
#include "render/device.h"

// hdr has a full mip chain (its 1x1 mip is the average brightness); stage[] read it back in turns (stageN); copies:
// how many times it was copied there since the targets were made.
struct GameImage {
    ID3D11Texture2D *hdr = nullptr, *bloom = nullptr, *stage[2] = {};
    ID3D11RenderTargetView *hdrRtv = nullptr, *bloomRtv = nullptr;
    ID3D11ShaderResourceView *hdrSrv = nullptr, *bloomSrv = nullptr;
    int stageN = 0, width = 0, height = 0;
    UINT mips = 1, copies = 0;
    float ev = 11;
};

struct GameView {
    bool shown = false, follow = false, placed = false;
    XMFLOAT3 position{};
    float yaw = 0, pitch = 0;
    // Degrees; 0: from the test copy's user.cfg (fov / 1.2, measured). wantWidth is applied by gv_resize.
    float fovH = 0;
    int width = 640, height = 360, wantWidth = 0;
    // Overrides; 1 = the game's own units.
    float sun = 1, exposureScale = 1;
    bool ok = false;
    std::string error, source;
    GameImage image;
    SceneDepth depth;
    ID3D11Texture2D* out = nullptr;
    ID3D11RenderTargetView* outRtv = nullptr;
    ID3D11ShaderResourceView* outSrv = nullptr;
    // rgbOnly keeps the cleared alpha: the game writes alpha 0 and ImGui blends by alpha.
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader *bloomPs = nullptr, *tmPs = nullptr, *tmSrgbPs = nullptr;
    ID3D11Buffer *cbFrame = nullptr, *cbMat = nullptr, *cbBloom = nullptr;
    ID3D11SamplerState* lin = nullptr;
    ID3D11BlendState* rgbOnly = nullptr;
};

void gv_place_here(Renderer& renderer);
// Once a frame, before the UI draws.
void gv_resize(Renderer& renderer);
void gv_render(Editor& editor, Renderer& renderer, UiState& ui, float dt, bool blocking = false);
void gv_lines(Settings& settings, Renderer& renderer);
bool game_look_on(const Renderer& renderer);
ID3D11RenderTargetView* game_look_begin(Editor& editor, Renderer& renderer, UINT width, UINT height);
void game_look_measure(Editor& editor, Renderer& renderer);
void game_look_end(Editor& editor, Renderer& renderer, ID3D11RenderTargetView* rtv, const SceneDepth& depth);
bool envb(Project& project, const char* key, bool def);
float envf(Project& project, const char* key, float def);
XMFLOAT4 envv(const Project& project, const char* key, XMFLOAT4 def);
ID3DBlob* gv_compile(Renderer& renderer, const std::string& src, const char* name, const char* entry,
                     const char* target, const D3D_SHADER_MACRO* defs);
float half_to_float(uint16_t value);
void ui_gameview(Renderer& renderer, float screenWidth, float top);
