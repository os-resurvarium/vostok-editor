// An effect played in fixed steps and drawn with an orbit camera into a picture of its own. The preview pane, its
// live tile, the Particles tab's thumbnails and --particle-shots draw through it.
#pragma once
#include "browser/orbit.h"
#include "render/particles.h"
#include "render/preview_target.h"

// background: linear; hidden: the emitters not drawn (null: all drawn).
struct ParticleView {
    Orbit orbit;
    float background[4] = {0, 0, 0, 1};
    bool grid = false, bounds = false;
    const std::vector<char>* hidden = nullptr;
};

// pending: playing time not stepped yet; drawn: the particles drawn in the picture.
struct ParticlePreview {
    std::string name;
    const FxEffect* effect = nullptr;
    FxRun run;
    float pending = 0;
    PreviewTarget target;
    int drawn = 0;
    double stepMs = 0, worstStepMs = 0, drawMs = 0, worstDrawMs = 0;
};

// The same seed everywhere: the same picture in every run.
static const uint32_t kPreviewSeed = 1;

void particle_frame(Orbit& orbit, const FxRun& run);
int particle_render(Log& log, Renderer& renderer, const FxEffect& effect, const FxRun& run, const ParticleView& view,
                    ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, int size);
bool particle_preview_show(Vfs& vfs, Renderer& renderer, ParticlePreview& preview, const std::string& name);
void particle_preview_play(ParticlePreview& preview, float seconds, bool loop);
void particle_preview_seek(ParticlePreview& preview, float time);
ID3D11ShaderResourceView* particle_preview_draw(Log& log, Renderer& renderer, ParticlePreview& preview,
                                                const ParticleView& view, int size);
void particle_preview_release(ParticlePreview& preview);
