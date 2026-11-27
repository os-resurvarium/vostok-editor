// Headless --particle-bench: the Particles tab, preview and anomaly effects' costs, offscreen with the whole UI.
#include "cli/cli.h"
#include "app/editor.h"
#include "browser/particle_preview.h"
#include "browser/thumbnails.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "ui/ui.h"

// kHeavyEffect: about 500 particles.
static const char* const kHeavyEffect = "fx/artifacts/human_onix";
static const int kMeasuredFrames = 300;
static const int kScenePicture = 900;

struct ParticleBench {
    std::string text;
    double worstFrameMs = 0;
};

static void count_worst(ParticleBench& bench, const FrameTimes& times) {
    for (double milliseconds : times.milliseconds)
        bench.worstFrameMs = std::max(bench.worstFrameMs, milliseconds);
}
static void bench_tab(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                      ParticleBench& bench) {
    FrameTimes indexing;
    while (editor.assets.stage != IX_DONE && indexing.milliseconds.size() < 100000)
        indexing.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    ui.browser.tab = A_PARTICLE;
    ui.browser.tabsReady = false;
    for (int frame = 0; frame < 3; frame++)
        bench_frame(editor, renderer, ui, target);
    FrameTimes scrolling = scroll_through(editor, renderer, ui, target);
    FrameTimes finishing;
    while (renderer.thumbs.waiting > 0 && finishing.milliseconds.size() < 10000)
        finishing.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    const ThumbStats& stats = renderer.thumbs.stats;
    char text[400];
    snprintf(
        text, sizeof text,
        "Particles tab: %d effects, %d columns; effect thumbnails made: %d (work per thumbnail mean %.2f ms, worst "
        "%.2f ms; longest slice of one frame %.2f ms)\n",
        (int)ui.browser.rows.size(), ui.browser.columns, stats.effects,
        stats.effects ? stats.effectMs / stats.effects : 0, stats.worstEffectMs, stats.worstEffectSliceMs);
    bench.text += indexing.line("frames while indexing") + text +
                  scrolling.line("scrolling the first time, thumbnails made") +
                  finishing.line("frames until the last thumbnail") + thumb_lines(renderer.thumbs);
    count_worst(bench, scrolling);
    count_worst(bench, finishing);
}
static void bench_preview(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                          ParticleBench& bench) {
    const Asset* heavy = find_asset(editor.assets, A_PARTICLE, kHeavyEffect);
    if (!heavy) {
        bench.text += std::string("preview: ") + kHeavyEffect + " not in the index\n";
        return;
    }
    ui.browser.search.clear();
    ui.browser.selected[A_PARTICLE] = (int)(heavy - editor.assets.assets[A_PARTICLE].data());
    ui.browser.particles.bounds = true;
    renderer.clockStopped = false;
    ParticlePreview& preview = renderer.particlePreview;
    bench_frame(editor, renderer, ui, target);  // shows and frames it (its peak search: not counted)
    preview.worstStepMs = 0;
    preview.worstDrawMs = 0;
    FrameTimes playing;
    double stepTotal = 0, drawTotal = 0;
    for (int frame = 0; frame < kMeasuredFrames; frame++) {
        playing.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
        stepTotal += preview.stepMs;
        drawTotal += preview.drawMs;
    }
    renderer.clockStopped = true;
    char text[400];
    snprintf(text, sizeof text,
             "preview of %s: %d particles at the end; stepping mean %.3f ms, worst %.3f ms; drawing (CPU) mean %.3f "
             "ms, worst %.3f ms; the live tile shows the same picture (no work of its own)\n",
             kHeavyEffect, fx_count(preview.run), stepTotal / kMeasuredFrames, preview.worstStepMs,
             drawTotal / kMeasuredFrames, preview.worstDrawMs);
    bench.text += text + playing.line("frames with the preview playing");
    count_worst(bench, playing);
}
static int busiest_spot(Editor& editor) {
    Anomalies& anomalies = editor.anomalies;
    anom_scan(editor.project, anomalies);
    int busiest = -1, mostNear = -1;
    for (int spot = 0; spot < (int)anomalies.spots.size(); spot++) {
        float at[3] = {0, 0, 0};
        getv(obj(editor.project, L_CLIENT, anomalies.spots[spot].kinds[0].core), "position", at);
        int neighbours = 0;
        for (const AnomSpot& other : anomalies.spots) {
            float there[3] = {0, 0, 0};
            getv(obj(editor.project, L_CLIENT, other.kinds[0].core), "position", there);
            neighbours += hypotf(there[0] - at[0], there[2] - at[2]) < anomalies.effectDistance;
        }
        if (neighbours > mostNear) {
            busiest = spot;
            mostNear = neighbours;
        }
    }
    return busiest;
}
static void bench_anomalies(Editor& editor, Renderer& renderer, UiState& ui, ParticleBench& bench) {
    int spot = busiest_spot(editor);
    if (spot < 0) {
        bench.text += "anomalies: the map has none\n";
        return;
    }
    float at[3] = {0, 0, 0};
    getv(obj(editor.project, L_CLIENT, editor.anomalies.spots[spot].kinds[0].core), "position", at);
    renderer.cam.pos = {at[0] - 12, at[1] + 6, at[2] - 12};
    renderer.cam.yaw = XM_PIDIV4;
    renderer.cam.pitch = -0.35f;
    editor.anomalies.state = 1;
    PreviewTarget target;
    preview_target_make(renderer, target, kScenePicture);
    FrameTimes without, with;
    for (int pass = 0; pass < 2; pass++) {
        renderer.fxOff = pass == 0;
        renderer.particles.worstFrameMs = 0;
        for (int frame = 0; frame < kMeasuredFrames; frame++) {
            auto started = std::chrono::steady_clock::now();
            render_scene(editor, renderer, ui, kScenePicture, kScenePicture, target.rtv,
                         SceneDepth{nullptr, target.dsv});
            renderer.ctx->Flush();
            (pass ? with : without)
                .milliseconds.push_back(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
    }
    preview_target_release(target);
    char text[300];
    snprintf(text, sizeof text,
             "anomalies at the busiest spot of %s (%d spots, active state): %d effects playing, %d particles drawn; "
             "their stepping and drawing worst %.2f ms of a frame (CPU)\n",
             editor.project.name.c_str(), (int)editor.anomalies.spots.size(), (int)renderer.particles.runs.size(),
             renderer.particles.drawn, renderer.particles.worstFrameMs);
    bench.text +=
        text + without.line("3D view frames without the effects") + with.line("3D view frames with the effects");
}

int cli_particle_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    fs::path data = args.out.parent_path() / "particle_bench_data";
    std::error_code ignored;
    fs::remove_all(data, ignored);
    editor.settings.workspaces = {Workspace{"bench", editor.settings.game069.u8string(), "", "", data.u8string()}};
    editor.settings.wsOpen = 0;
    start_offscreen_ui(editor, renderer, ui);
    BenchTarget target = make_bench_target(renderer);
    ui.browser.shown = true;
    ParticleBench bench;
    bench.text = "particles, " + std::to_string(kBenchTargetWidth) + " x " + std::to_string(kBenchTargetHeight) +
                 ", map " + args.project + ", tiles " + std::to_string(ui.browser.tileSize) + " px\n";
    bench_tab(editor, renderer, ui, target, bench);
    bench_preview(editor, renderer, ui, target, bench);
    bench_anomalies(editor, renderer, ui, bench);
    bool fast = bench.worstFrameMs <= 20;
    bench.text += fast ? "OK: no scrolling or preview frame over 20 ms\n"
                       : "SLOW: a scrolling or preview frame took over 20 ms\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(bench.text.data(), 1, bench.text.size(), file);
        fclose(file);
    }
    return fast ? 0 : 1;
}
