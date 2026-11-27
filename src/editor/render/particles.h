// Drawing the particle effects as camera-facing quads; the player itself (reading, stepping) is game/particles.
#pragma once
#include "core/common.h"
#include "game/particles.h"

// mask: transparency; null: none.
struct FxTextures {
    ID3D11ShaderResourceView *emission = nullptr, *mask = nullptr;
};

struct FxEffect {
    Fx fx;
    std::vector<FxTextures> textures;
};

// hidden[emitter] != 0: not drawn; null: all drawn.
struct FxDraw {
    const FxEffect* effect = nullptr;
    const FxRun* run = nullptr;
    XMFLOAT3 at{0, 0, 0};
    const std::vector<char>* hidden = nullptr;
};

// used: this frame still wants it.
struct SceneEffect {
    std::string name;
    const FxEffect* effect = nullptr;
    FxRun run;
    XMFLOAT3 pos{0, 0, 0};
    bool used = false;
};

struct FxVertex {
    XMFLOAT3 position;
    XMFLOAT2 uv;
    XMFLOAT4 colour;
};

// cap: the vertex buffer's size in vertices; vertices: reused, filled anew per emitter; gain: the Anomalies
// window's brightness; times in ms.
struct Particles {
    std::unordered_map<std::string, std::unique_ptr<FxEffect>> effects;
    std::vector<SceneEffect> runs;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer *vb = nullptr, *cb = nullptr;
    ID3D11BlendState* add = nullptr;
    UINT cap = 0;
    std::vector<FxVertex> vertices;
    bool initialized = false;
    float gain = 1.0f;
    int drawn = 0;
    double frameMs = 0, worstFrameMs = 0;
};

void fx_load_effect(Vfs& vfs, Renderer& renderer, const std::string& name, FxEffect& effect);
const FxEffect* fx_effect(Vfs& vfs, Renderer& renderer, const std::string& name);
bool fx_drawn(const FxEffect& effect, size_t emitter);
int fx_draw(Log& log, Renderer& renderer, FXMMATRIX view, const std::vector<FxDraw>& draws);
void particles_begin(Particles& particles);
void fx_want(Vfs& vfs, Renderer& renderer, const std::string& name, XMFLOAT3 pos);
int particles_end(Log& log, Renderer& renderer, FXMMATRIX view, float dt);
