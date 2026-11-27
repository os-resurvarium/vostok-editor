// Drawing the particle effects as camera-facing quads, one draw call per emitter; unwanted scene effects are dropped.
#include "render/particles.h"
#include "core/log.h"
#include "render/renderer.h"
#include "render/textures.h"

static const char* kFxShader = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
};
cbuffer FxConstants : register(b2) {
    // x: emission texture bound, y: brightness, z: mask (0 none, 2 green, 4 alpha), w: additive
    float4 fxParams;
};
Texture2D tFx : register(t0);
Texture2D tMask : register(t1);
SamplerState sWrap : register(s0);

struct VertexIn {
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 col : COLOR;
};
struct VertexOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 col : COLOR;
};

VertexOut vs(VertexIn input) {
    VertexOut output;
    output.pos = mul(float4(input.pos, 1), viewProj);
    output.uv = input.uv;
    output.col = input.col;
    return output;
}

// Particle colour: emission texture x vertex colour x brightness; opacity from the transparency texture's alpha or
// green, else the vertex colour's alpha alone (as the game's forward shader: a constant without the texture).
float4 ps(VertexOut input) : SV_Target {
    float3 color = fxParams.x > 0 ? tFx.Sample(sWrap, input.uv).rgb : 1;
    float4 mask = tMask.Sample(sWrap, input.uv);
    float alpha = fxParams.z > 3.5 ? mask.a : fxParams.z > 1.5 ? mask.g : 1;
    return float4(color * input.col.rgb * fxParams.y, alpha * saturate(input.col.a));
}
)";

// Once; false on failure.
static bool fx_init(Log& log, Renderer& renderer) {
    if (renderer.particles.initialized)
        return renderer.particles.vs && renderer.particles.ps;
    renderer.particles.initialized = true;

    ID3DBlob *blob = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(kFxShader, strlen(kFxShader), "fx", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &blob, &err))) {
        logln(log, err ? (const char*)err->GetBufferPointer() : "fx vs");
        return false;
    }
    renderer.dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &renderer.particles.vs);
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    renderer.dev->CreateInputLayout(layout, 3, blob->GetBufferPointer(), blob->GetBufferSize(),
                                    &renderer.particles.layout);
    blob->Release();

    if (FAILED(D3DCompile(kFxShader, strlen(kFxShader), "fx", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &blob, &err))) {
        logln(log, err ? (const char*)err->GetBufferPointer() : "fx ps");
        return false;
    }
    renderer.dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &renderer.particles.ps);
    blob->Release();

    // Additive blending: colour * alpha added to the picture, the picture's alpha kept.
    D3D11_BLEND_DESC blendDesc{};
    auto& target = blendDesc.RenderTarget[0];
    target.BlendEnable = TRUE;
    target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    target.DestBlend = D3D11_BLEND_ONE;
    target.BlendOp = D3D11_BLEND_OP_ADD;
    target.SrcBlendAlpha = D3D11_BLEND_ZERO;
    target.DestBlendAlpha = D3D11_BLEND_ONE;
    target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    renderer.dev->CreateBlendState(&blendDesc, &renderer.particles.add);
    D3D11_BUFFER_DESC constantDesc{16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    renderer.dev->CreateBuffer(&constantDesc, nullptr, &renderer.particles.cb);
    return renderer.particles.vs && renderer.particles.ps;
}

// The textures go to the renderer's caches in use; an empty effect when the file cannot be read.
void fx_load_effect(Vfs& vfs, Renderer& renderer, const std::string& name, FxEffect& effect) {
    fx_load_file(vfs, name, effect.fx);
    for (const FxEmitter& emitter : effect.fx.emitters)
        effect.textures.push_back({texture(vfs, renderer, emitter.emissionTexture, true),
                                   texture(vfs, renderer, emitter.maskTexture, false)});
}
// The scene and the preview share it.
const FxEffect* fx_effect(Vfs& vfs, Renderer& renderer, const std::string& name) {
    auto found = renderer.particles.effects.find(name);
    if (found != renderer.particles.effects.end())
        return found->second.get();
    auto effect = std::make_unique<FxEffect>();
    fx_load_effect(vfs, renderer, name, *effect);
    return (renderer.particles.effects[name] = std::move(effect)).get();
}

// True when the preview draws an emitter: a billboard (the game skips trail emitters) with a texture to draw.
bool fx_drawn(const FxEffect& effect, size_t emitter) {
    const FxTextures& textures = effect.textures[emitter];
    return effect.fx.emitters[emitter].billboard && (textures.emission || textures.mask);
}

// Fills the vertices of one emitter's particles: two triangles each, turned by the particle's rotation, with the
// colour and sub-image of its age; right and up: the camera's directions.
static void emitter_vertices(const FxEmitter& emitter, const std::vector<FxParticle>& particles, XMFLOAT3 at,
                             XMFLOAT3 right, XMFLOAT3 up, std::vector<FxVertex>& vertices) {
    vertices.clear();
    int frames = emitter.subU * emitter.subV;
    float frameWidth = 1.f / emitter.subU;
    float frameHeight = 1.f / emitter.subV;
    for (const FxParticle& particle : particles) {
        float ageFraction = particle.life > 0 ? particle.age / particle.life : 0;
        float halfX = particle.width * 0.5f;
        float halfY = particle.height * 0.5f;
        float cosRot = cosf(particle.rotation);
        float sinRot = sinf(particle.rotation);
        XMFLOAT3 centre{at.x + particle.position.x, at.y + particle.position.y, at.z + particle.position.z};
        XMFLOAT4 colour = fx_colour(emitter, ageFraction, particle.colourBlend);
        int frame = frames > 1 ? std::min((int)(ageFraction * frames), frames - 1) : 0;
        float frameU = (frame % emitter.subU) * frameWidth;
        float frameV = (frame / emitter.subU) * frameHeight;
        // One corner: (-1..1, -1..1) turned by the rotation.
        auto corner = [&](float cornerX, float cornerY, float texU, float texV) {
            float offsetRight = (cornerX * cosRot - cornerY * sinRot) * halfX;
            float offsetUp = (cornerX * sinRot + cornerY * cosRot) * halfY;
            vertices.push_back({{centre.x + right.x * offsetRight + up.x * offsetUp,
                                 centre.y + right.y * offsetRight + up.y * offsetUp,
                                 centre.z + right.z * offsetRight + up.z * offsetUp},
                                {frameU + texU * frameWidth, frameV + texV * frameHeight},
                                colour});
        };
        corner(-1, 1, 0, 0);
        corner(1, 1, 1, 0);
        corner(-1, -1, 0, 1);
        corner(1, 1, 1, 0);
        corner(1, -1, 1, 1);
        corner(-1, -1, 0, 1);
    }
}

// Uploads the vertices (the buffer grows to twice the size when needed) and the emitter's constants, and draws them.
static void draw_emitter(Renderer& renderer, const FxEmitter& emitter, const FxTextures& textures) {
    Particles& particles = renderer.particles;
    std::vector<FxVertex>& vertices = particles.vertices;
    if (vertices.size() > particles.cap) {
        release(particles.vb);
        particles.cap = (UINT)vertices.size() * 2;
        D3D11_BUFFER_DESC bufferDesc{particles.cap * (UINT)sizeof(FxVertex),
                                     D3D11_USAGE_DYNAMIC,
                                     D3D11_BIND_VERTEX_BUFFER,
                                     D3D11_CPU_ACCESS_WRITE,
                                     0,
                                     0};
        renderer.dev->CreateBuffer(&bufferDesc, nullptr, &particles.vb);
    }
    D3D11_MAPPED_SUBRESOURCE mapped;
    renderer.ctx->Map(particles.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, vertices.data(), vertices.size() * sizeof(FxVertex));
    renderer.ctx->Unmap(particles.vb, 0);
    renderer.ctx->Map(particles.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    float constants[4] = {textures.emission ? 1.f : 0.f, particles.gain * emitter.gain,
                          textures.mask ? 1.f + emitter.maskChannel : 0.f, emitter.additive ? 1.f : 0.f};
    memcpy(mapped.pData, constants, 16);
    renderer.ctx->Unmap(particles.cb, 0);
    UINT stride = sizeof(FxVertex), offset = 0;
    renderer.ctx->IASetVertexBuffers(0, 1, &particles.vb, &stride, &offset);
    ID3D11ShaderResourceView* views[2] = {textures.emission, textures.mask};
    renderer.ctx->PSSetShaderResources(0, 2, views);
    renderer.ctx->OMSetBlendState(emitter.additive ? particles.add : renderer.bsAlpha, nullptr, 0xffffffff);
    renderer.ctx->Draw((UINT)vertices.size(), 0);
}

// Draws playing effects as camera-facing quads with the frame constants bound (the view gives the camera's right and
// up); returns the particles drawn. Leaves alpha blending and the lines' depth state set.
int fx_draw(Log& log, Renderer& renderer, FXMMATRIX view, const std::vector<FxDraw>& draws) {
    if (draws.empty() || !fx_init(log, renderer))
        return 0;
    XMFLOAT4X4 viewMatrix;
    XMStoreFloat4x4(&viewMatrix, view);
    XMFLOAT3 right{viewMatrix._11, viewMatrix._21, viewMatrix._31}, up{viewMatrix._12, viewMatrix._22, viewMatrix._32};
    renderer.ctx->IASetInputLayout(renderer.particles.layout);
    renderer.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    renderer.ctx->VSSetShader(renderer.particles.vs, nullptr, 0);
    renderer.ctx->PSSetShader(renderer.particles.ps, nullptr, 0);
    renderer.ctx->VSSetConstantBuffers(0, 1, &renderer.cbFrame);  // the sky pass may have bound its own
    renderer.ctx->PSSetConstantBuffers(2, 1, &renderer.particles.cb);
    renderer.ctx->PSSetSamplers(0, 1, &renderer.sWrap);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    renderer.ctx->RSSetState(renderer.rsNone);
    int total = 0;
    for (const FxDraw& draw : draws) {
        if (!draw.effect || !draw.run)
            continue;
        for (size_t emitter = 0; emitter < draw.run->particles.size(); emitter++) {
            bool hidden = draw.hidden && emitter < draw.hidden->size() && (*draw.hidden)[emitter];
            if (hidden || !fx_drawn(*draw.effect, emitter) || draw.run->particles[emitter].empty())
                continue;
            const FxEmitter& emitterData = draw.effect->fx.emitters[emitter];
            emitter_vertices(emitterData, draw.run->particles[emitter], draw.at, right, up,
                             renderer.particles.vertices);
            draw_emitter(renderer, emitterData, draw.effect->textures[emitter]);
            total += (int)draw.run->particles[emitter].size();
        }
    }
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    return total;
}

// A seed for a scene effect from its name and place, so an effect starts the same in every run.
static uint32_t scene_seed(const std::string& name, XMFLOAT3 pos) {
    uint32_t hash = 2166136261u;
    for (char letter : name)
        hash = (hash ^ (uint8_t)letter) * 16777619u;
    uint32_t bits[3];
    memcpy(bits, &pos, sizeof bits);
    for (uint32_t part : bits)
        hash = (hash ^ part) * 16777619u;
    return hash;
}

// Keeps an effect playing at a position this frame, or starts it there (a headless shot warms it up first).
void fx_want(Vfs& vfs, Renderer& renderer, const std::string& name, XMFLOAT3 pos) {
    if (name.empty())
        return;
    for (SceneEffect& playing : renderer.particles.runs)
        if (playing.name == name && fabsf(playing.pos.x - pos.x) + fabsf(playing.pos.z - pos.z) < 0.01f) {
            playing.pos = pos;
            playing.used = true;
            return;
        }
    SceneEffect playing;
    playing.name = name;
    playing.effect = fx_effect(vfs, renderer, name);
    playing.pos = pos;
    playing.used = true;
    fx_start(playing.run, &playing.effect->fx, scene_seed(name, pos));
    for (float warmTime = 0; warmTime < renderer.fxWarm; warmTime += 1 / 30.f)
        fx_step(playing.run, 1 / 30.f);
    renderer.particles.runs.push_back(std::move(playing));
}

// Marks every scene effect unwanted; the frame wants the ones it plays again with fx_want.
void particles_begin(Particles& particles) {
    for (SceneEffect& playing : particles.runs)
        playing.used = false;
}

// Drops the scene effects no longer wanted, steps the rest by dt (at most 0.1 s) and draws them; returns the particles
// drawn.
int particles_end(Log& log, Renderer& renderer, FXMMATRIX view, float dt) {
    auto started = std::chrono::steady_clock::now();
    std::vector<SceneEffect>& runs = renderer.particles.runs;
    runs.erase(std::remove_if(runs.begin(), runs.end(), [](const SceneEffect& playing) { return !playing.used; }),
               runs.end());
    std::vector<FxDraw> draws;
    for (SceneEffect& playing : runs) {
        fx_step(playing.run, std::min(dt, 0.1f));
        draws.push_back({playing.effect, &playing.run, playing.pos, nullptr});
    }
    int drawn = fx_draw(log, renderer, view, draws);
    Particles& particles = renderer.particles;
    particles.frameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    particles.worstFrameMs = std::max(particles.worstFrameMs, particles.frameMs);
    return drawn;
}
