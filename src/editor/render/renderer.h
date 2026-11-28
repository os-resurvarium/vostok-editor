#pragma once
#include "core/common.h"
#include "browser/model_preview.h"
#include "browser/particle_preview.h"
#include "browser/texture_preview.h"
#include "browser/thumbnails.h"
#include "render/atmosphere.h"
#include "render/decals.h"
#include "render/device.h"
#include "render/gameview.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/particles.h"
#include "render/probe_bake.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/viewport.h"

// The largest texture size the renderer keeps (bigger mip levels are dropped).
static const int kMaxTextureSize = 2048;

struct Renderer {
    // Also the owner of the file pickers.
    HWND window = nullptr;
    // resizeW x resizeH: a pending resize (0: none).
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* swap = nullptr;
    ID3D11RenderTargetView *rtv = nullptr, *rtvSrgb = nullptr;
    SceneDepth depth;
    UINT width = 1600, height = 900, resizeW = 0, resizeH = 0;
    // lineCap: the line vertex buffer's size in vertices.
    ID3D11VertexShader *vs = nullptr, *lineVs = nullptr, *skyVs = nullptr;
    ID3D11PixelShader *ps = nullptr, *shadowPs = nullptr, *linePs = nullptr, *skyPs = nullptr;
    ID3D11InputLayout *layout = nullptr, *lineLayout = nullptr;
    ID3D11Buffer *cbFrame = nullptr, *cbObject = nullptr, *lineVb = nullptr;
    UINT lineCap = 0;
    // Probes for the game lighting's shaders (t8) and their reflection cubes (t18); the probe grid (cells t23, their
    // probe lists t24; probeGrid and probeGridSize as in FrameCB) lets each pixel find every probe that reaches it.
    ID3D11Buffer *probeBuf = nullptr, *probeCellBuf = nullptr, *probeListBuf = nullptr;
    ID3D11ShaderResourceView *probeSrv = nullptr, *probeCellSrv = nullptr, *probeListSrv = nullptr;
    XMFLOAT4 probeGrid{};
    int probeGridSize[4] = {};
    ProbeCubes probeCubes;
    ID3D11SamplerState *sWrap = nullptr, *sCmp = nullptr;
    ID3D11RasterizerState *rsBack = nullptr, *rsNone = nullptr, *rsFront = nullptr, *rsShadow = nullptr,
                          *rsShadowNone = nullptr, *rsDecal = nullptr;
    ID3D11DepthStencilState *dsLess = nullptr, *dsLines = nullptr;
    ID3D11BlendState *bsAlpha = nullptr, *bsMul = nullptr;
    ID3D11ShaderResourceView *white = nullptr, *flatNormal = nullptr;
    // 2: the far cascade; shadowCenter: where the near cascade was drawn last.
    ID3D11Texture2D *shadowTex = nullptr, *shadowTex2 = nullptr;
    ID3D11DepthStencilView *shadowDsv = nullptr, *shadowDsv2 = nullptr;
    ID3D11ShaderResourceView *shadowSrv = nullptr, *shadowSrv2 = nullptr;
    bool shadowDirty = true;
    XMFLOAT3 shadowCenter{1e9f, 0, 0};
    // Texture keys: name + colour space ("#s" sRGB, "#l" linear); defaultMat: for surfaces without one.
    std::unordered_map<std::string, ID3D11ShaderResourceView*> textures;
    std::unordered_map<std::string, std::unique_ptr<Material>> materials;
    Material defaultMat;
    std::unordered_map<std::string, std::unique_ptr<Model>> models;
    // UseCaches lowers it while a thumbnail loads its model.
    int maxTextureSize = kMaxTextureSize;
    Camera cam;
    View view;
    float fovY = XMConvertToRadians(60);
    XMFLOAT4X4 viewProj{}, shadowVP{}, shadowVP2{};
    // See kShader.
    XMFLOAT4 skyTop{}, fogParams{}, apA{}, apB{}, apC{}, apD{}, apE{}, apF{}, apG{};
    // Two vertices per line.
    std::vector<LineV> lines;
    // topSize in m; heightPass: opaque collision models only; waterPass: only the water surfaces.
    bool top = false;
    float topSize = 300;
    XMFLOAT2 topCenter{0, 0};
    bool heightPass = false, waterPass = false;
    // drawingGameView: no editor overlays; gameLighting: the game's units into an HDR target (1 = the game's own).
    // noAmbient: the probe bake's first pass; skyDiskScale takes the sun disk out (the game adds the sun itself).
    bool drawingGameView = false, gameLighting = false;
    float gvExposureMul = 1, gameSun = 1;
    bool noAmbient = false;
    float skyDiskScale = 1;
    // Turns the clouds and moves the film grain; stopped at 0 in headless runs, so a shot is the same every run.
    ULONGLONG clockStart = 0;
    bool clockStopped = false;
    // fxOff: headless shots without --anomalies; fxWarm: the warm-up seconds of a headless shot.
    bool fxOff = false;
    float fxWarm = 0;
    ThumbCache thumbs;
    ModelPreview preview, materialPreview;
    ParticlePreview particlePreview;
    TexturePreview texturePreview;
    GameView gameView;
    GameImage viewImage;
    Atmosphere atmosphere;
    ProbeBake probeBake;
    Particles particles;
    DecalPass decals;
};

// Milliseconds since the renderer started; 0 while the clock is stopped.
inline ULONGLONG render_milliseconds(const Renderer& renderer) {
    return renderer.clockStopped ? 0 : GetTickCount64() - renderer.clockStart;
}
