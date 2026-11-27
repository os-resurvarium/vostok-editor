#include "browser/particle_preview.h"
#include "render/renderer.h"
#include "render/scene.h"

// kMaxStepsPerFrame: a slow frame does not pile up work; kEmpty*: the box framed when no particle lives yet.
static const uint32_t kGridColour = 0x50FFFFFFu;
static const uint32_t kGridAxisColour = 0x90FFFFFFu;
static const uint32_t kBoundsColour = 0xFF40D0FFu;
static const int kMaxStepsPerFrame = 30;
static const XMFLOAT3 kEmptyLow{-1, 0, -1}, kEmptyHigh{1, 2, 1};

// Frames the middle 80 % of the particles' centres on each axis, widened by their middle size, so a few strays do
// not shrink the picture; the effect's origin stays in view.
void particle_frame(Orbit& orbit, const FxRun& run) {
    std::vector<float> axes[3], sizes;
    for (const std::vector<FxParticle>& particles : run.particles)
        for (const FxParticle& particle : particles) {
            axes[0].push_back(particle.position.x);
            axes[1].push_back(particle.position.y);
            axes[2].push_back(particle.position.z);
            sizes.push_back(std::max(particle.width, particle.height));
        }
    if (sizes.empty()) {
        orbit_frame(orbit, kEmptyLow, kEmptyHigh);
        return;
    }
    std::sort(sizes.begin(), sizes.end());
    float half = sizes[sizes.size() / 2] / 2;
    float low[3], high[3];
    for (int axis = 0; axis < 3; axis++) {
        std::vector<float>& values = axes[axis];
        std::sort(values.begin(), values.end());
        low[axis] = std::min(values[values.size() / 10] - half, 0.f);
        high[axis] = std::max(values[values.size() * 9 / 10] + half, 0.f);
    }
    orbit_frame(orbit, {low[0], low[1], low[2]}, {high[0], high[1], high[2]});
}

// 1 m squares on the effect's floor (y = 0) around the camera's target, the lines through the origin brighter.
static void grid_lines(Renderer& renderer, const Orbit& orbit) {
    int reach = std::clamp((int)ceilf(orbit.distance), 2, 40);
    int centreX = (int)roundf(orbit.target.x);
    int centreZ = (int)roundf(orbit.target.z);
    for (int offset = -reach; offset <= reach; offset++) {
        float x = (float)(centreX + offset);
        float z = (float)(centreZ + offset);
        line(renderer, {x, 0, (float)(centreZ - reach)}, {x, 0, (float)(centreZ + reach)},
             centreX + offset == 0 ? kGridAxisColour : kGridColour);
        line(renderer, {(float)(centreX - reach), 0, z}, {(float)(centreX + reach), 0, z},
             centreZ + offset == 0 ? kGridAxisColour : kGridColour);
    }
}

// Returns the particles drawn.
int particle_render(Log& log, Renderer& renderer, const FxEffect& effect, const FxRun& run, const ParticleView& view,
                    ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, int size) {
    renderer.ctx->OMSetRenderTargets(1, &rtv, dsv);
    renderer.ctx->ClearRenderTargetView(rtv, view.background);
    renderer.ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, (float)size, (float)size, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    XMFLOAT4X4 viewProjection;
    XMStoreFloat4x4(&viewProjection, orbit_view_projection(view.orbit));
    XMFLOAT3 editorCamera = renderer.cam.pos;
    renderer.cam.pos = orbit_eye(view.orbit);
    set_frame(renderer, viewProjection, 1, {0, 1, 0}, 0, {0, 0, 0}, {0, 0, 0, 0}, false);
    renderer.cam.pos = editorCamera;
    bind_mesh_pipeline(renderer, false);  // the frame constants for the lines
    renderer.lines.clear();
    if (view.grid)
        grid_lines(renderer, view.orbit);
    XMFLOAT3 low, high;
    if (view.bounds && fx_bounds(run, low, high))
        box_lines(renderer, XMMatrixIdentity(), low, high, kBoundsColour);
    renderer.ctx->OMSetBlendState(renderer.bsAlpha, nullptr, 0xffffffff);
    renderer.ctx->OMSetDepthStencilState(renderer.dsLines, 0);
    draw_lines(renderer);
    renderer.lines.clear();
    int drawn = fx_draw(log, renderer, orbit_view(view.orbit), {{&effect, &run, {0, 0, 0}, view.hidden}});
    renderer.ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    return drawn;
}

// From its start; true when it is another effect than before.
bool particle_preview_show(Vfs& vfs, Renderer& renderer, ParticlePreview& preview, const std::string& name) {
    if (preview.name == name)
        return false;
    preview.name = name;
    preview.effect = fx_effect(vfs, renderer, name);
    fx_start(preview.run, &preview.effect->fx, kPreviewSeed);
    preview.pending = 0;
    return true;
}

// In steps of kFxStep (the rest waits for the next frame); with loop, it starts again after its length.
void particle_preview_play(ParticlePreview& preview, float seconds, bool loop) {
    if (!preview.effect)
        return;
    auto started = std::chrono::steady_clock::now();
    preview.pending = std::min(preview.pending + seconds, kFxStep * kMaxStepsPerFrame);
    float length = fx_length(preview.effect->fx);
    while (preview.pending >= kFxStep) {
        preview.pending -= kFxStep;
        if (loop && preview.run.time + kFxStep > length)
            fx_start(preview.run, preview.run.fx, kPreviewSeed);
        fx_step(preview.run, kFxStep);
    }
    preview.stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstStepMs = std::max(preview.worstStepMs, preview.stepMs);
}

// Plays the effect from its start to there: the same particles as playing to it.
void particle_preview_seek(ParticlePreview& preview, float time) {
    if (!preview.effect)
        return;
    auto started = std::chrono::steady_clock::now();
    fx_seek(preview.run, time);
    preview.pending = 0;
    preview.stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstStepMs = std::max(preview.worstStepMs, preview.stepMs);
}

ID3D11ShaderResourceView* particle_preview_draw(Log& log, Renderer& renderer, ParticlePreview& preview,
                                                const ParticleView& view, int size) {
    preview_target_make(renderer, preview.target, size);
    if (!preview.effect)
        return preview.target.srv;
    auto started = std::chrono::steady_clock::now();
    preview.drawn = particle_render(log, renderer, *preview.effect, preview.run, view, preview.target.rtv,
                                    preview.target.dsv, size);
    preview.drawMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    preview.worstDrawMs = std::max(preview.worstDrawMs, preview.drawMs);
    return preview.target.srv;
}

void particle_preview_release(ParticlePreview& preview) {
    preview_target_release(preview.target);
    preview = ParticlePreview{};
}
