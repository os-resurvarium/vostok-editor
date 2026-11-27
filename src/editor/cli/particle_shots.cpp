// Headless --particle-shots: chosen effects drawn by the particle preview at fixed times, to compare with the game.
#include "cli/cli.h"
#include "app/editor.h"
#include "browser/particle_preview.h"
#include "render/capture.h"
#include "render/renderer.h"

static const int kShotSize = 512;

// frame: side (m) of the box framed around the particles' middle; 0: as the preview frames them.
struct ParticleShot {
    const char* name;
    float time;
    const char* why;
    float frame;
};
static const ParticleShot kShots[] = {
    {"fx/anomaly/chemical_anom", 2.0f, "7 curves with tangents (an anomaly)", 0},
    {"fx/environment/tornado", 7.0f, "7 curves with tangents (its rate peaks at 7 s), turbulence", 0},
    {"fx/environment/level_09/sand_vortex", 3.0f, "6 curves with tangents, turbulence", 0},
    {"fx/artifacts/pre_zhivokost2", 6.0f, "3 Smooth Perlin turbulence actions (an anomaly of the maps)", 0},
    {"fx/artifacts/human_onix", 2.0f, "5 trail emitters (not drawn, as in the game), turbulence", 0},
    {"fx/artifacts/pre_mochalka2", 5.0f, "4 kill volumes, 3 turbulence actions", 0},
    {"fx/environment/leaflet", 10.0f, "Perlin turbulence (leaves spread over 20 m: a 5 m box framed)", 5},
    {"fx/weapons/attach/dtk12", 0.05f, "16 curves with tangents (a muzzle flash)", 0},
    {"fx/material_hits/sand", 0.3f, "5 curves with tangents, acceleration, turbulence", 0},
    {"fx/fire/burn", 3.0f, "2 turbulence actions, fire", 0},
};

// The median particle size (m) and the largest side of the centres' box (m); 0 when none lives.
static std::pair<float, float> size_and_spread(const std::vector<FxParticle>& particles) {
    if (particles.empty())
        return {0.f, 0.f};
    std::vector<float> sizes;
    XMFLOAT3 low = particles[0].position, high = particles[0].position;
    for (const FxParticle& particle : particles) {
        sizes.push_back(std::max(particle.width, particle.height));
        low = {std::min(low.x, particle.position.x), std::min(low.y, particle.position.y),
               std::min(low.z, particle.position.z)};
        high = {std::max(high.x, particle.position.x), std::max(high.y, particle.position.y),
                std::max(high.z, particle.position.z)};
    }
    std::sort(sizes.begin(), sizes.end());
    return {sizes[sizes.size() / 2], std::max({high.x - low.x, high.y - low.y, high.z - low.z})};
}
static void frame_middle(Orbit& orbit, const FxRun& run, float side) {
    std::vector<float> axes[3];
    for (const std::vector<FxParticle>& particles : run.particles)
        for (const FxParticle& particle : particles) {
            axes[0].push_back(particle.position.x);
            axes[1].push_back(particle.position.y);
            axes[2].push_back(particle.position.z);
        }
    float middle[3] = {0, 0, 0};
    for (int axis = 0; axis < 3 && !axes[axis].empty(); axis++) {
        std::sort(axes[axis].begin(), axes[axis].end());
        middle[axis] = axes[axis][axes[axis].size() / 2];
    }
    float half = side / 2;
    orbit_frame(orbit, {middle[0] - half, middle[1] - half, middle[2] - half},
                {middle[0] + half, middle[1] + half, middle[2] + half});
}
static std::string shot_lines(int number, const ParticleShot& shot, const FxEffect& effect, const FxRun& run,
                              int drawn) {
    char text[600];
    snprintf(text, sizeof text, "%02d %s at %.2f s: %d particles alive, %d drawn (%s)\n", number, shot.name, shot.time,
             fx_count(run), drawn, shot.why);
    std::string lines = text;
    for (size_t emitter = 0; emitter < effect.fx.emitters.size(); emitter++) {
        const FxEmitter& data = effect.fx.emitters[emitter];
        const char* how = data.trail ? "trail, not drawn" : fx_drawn(effect, emitter) ? "drawn" : "nothing to draw";
        std::pair<float, float> measure = size_and_spread(run.particles[emitter]);
        snprintf(text, sizeof text, "     %-24s %4d particles, size %.2f m, spread %.2f m, %s\n", data.name.c_str(),
                 (int)run.particles[emitter].size(), measure.first, measure.second, how);
        lines += text;
    }
    std::string unplayed;
    for (const auto& [what, count] : effect.fx.unplayed)
        unplayed += (unplayed.empty() ? "" : ", ") + what + " (" + std::to_string(count) + ")";
    return lines + "     not played: " + (unplayed.empty() ? "nothing" : unplayed) + "\n";
}

int cli_particle_shots(Editor& editor, Renderer& renderer, const CliArgs& args) {
    if (!args.vfsOk)
        return 2;
    std::error_code ignored;
    fs::create_directories(args.out, ignored);
    PreviewTarget target;
    preview_target_make(renderer, target, kShotSize);
    std::string report = "particle shots, " + std::to_string(kShotSize) + " px, seed " + std::to_string(kPreviewSeed) +
                         ", steps of 1/60 s\n";
    bool ok = true;
    int number = 1;
    for (const ParticleShot& shot : kShots) {
        const FxEffect* effect = fx_effect(editor.vfs, renderer, shot.name);
        ok &= effect->fx.found;
        FxRun run;
        fx_start(run, &effect->fx, kPreviewSeed);
        fx_seek(run, shot.time);
        ParticleView view;
        view.grid = true;
        memcpy(view.background, studio_light(PB_SKY).background, sizeof view.background);
        if (shot.frame > 0)
            frame_middle(view.orbit, run, shot.frame);
        else
            particle_frame(view.orbit, run);
        int drawn = particle_render(editor.log, renderer, *effect, run, view, target.rtv, target.dsv, kShotSize);
        std::string file = shot.name;
        file = file.substr(file.rfind('/') + 1);
        char prefix[8];
        snprintf(prefix, sizeof prefix, "%02d_", number);
        write_bmp(renderer, args.out / (prefix + file + ".bmp"), target.texture, kShotSize, kShotSize);
        report += shot_lines(number++, shot, *effect, run, drawn);
    }
    preview_target_release(target);
    if (FILE* file = _wfopen((args.out / "particle_shots.txt").c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return ok ? 0 : 1;
}
