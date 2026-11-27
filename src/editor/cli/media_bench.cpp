// Headless --media-bench: the Textures, Materials and Sounds tabs' costs, offscreen with the whole UI.
#include "cli/cli.h"
#include "app/editor.h"
#include "browser/material_preview.h"
#include "browser/texture_preview.h"
#include "browser/thumbnails.h"
#include "core/settings.h"
#include "project/prefabs.h"
#include "project/project.h"
#include "render/renderer.h"
#include "ui/ui.h"

static const int kMaterialStep = 64;
static const int kSoundRows = 600;
static const int kSoundRowsPerFrame = 8;

struct MediaBench {
    std::string text;
    double worstFrameMs = 0;
};

static void count_worst(MediaBench& bench, const FrameTimes& times) {
    for (double milliseconds : times.milliseconds)
        bench.worstFrameMs = std::max(bench.worstFrameMs, milliseconds);
}
static FrameTimes frames_while(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                               const std::function<bool()>& busy, size_t limit = 100000) {
    FrameTimes times;
    while (busy() && times.milliseconds.size() < limit)
        times.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    return times;
}

// Texture thumbnails come from their small mip levels; they have no disk cache.
static void bench_textures(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                           MediaBench& bench) {
    ui.browser.tab = A_TEXTURE;
    ui.browser.tabsReady = false;
    for (int frame = 0; frame < 3; frame++)
        bench_frame(editor, renderer, ui, target);
    FrameTimes first = scroll_through(editor, renderer, ui, target);
    char text[200];
    snprintf(text, sizeof text,
             "Textures tab: %d textures, %d columns, tiles %d px; thumbnails made: %d (mean %.3f ms)\n",
             (int)ui.browser.rows.size(), ui.browser.columns, ui.browser.tileSize, renderer.thumbs.stats.textures,
             renderer.thumbs.stats.textures ? renderer.thumbs.stats.textureMs / renderer.thumbs.stats.textures : 0);
    bench.text += text + first.line("scrolling every texture the first time");
    thumb_clear(renderer);
    FrameTimes again = scroll_through(editor, renderer, ui, target);
    bench.text += again.line("scrolling every texture again (memory cache emptied, files in the system's cache)");
    count_worst(bench, first);
    count_worst(bench, again);
}
static void bench_full_texture(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                               MediaBench& bench) {
    const std::vector<Asset>& textures = editor.assets.assets[A_TEXTURE];
    int largest = -1;
    for (int index = 0; index < (int)textures.size(); index++)
        if (textures[index].format == "DXT5" && textures[index].name.find("environment_probes") == std::string::npos &&
            (largest < 0 ||
             textures[index].width * textures[index].height > textures[largest].width * textures[largest].height))
            largest = index;
    if (largest < 0)
        return;
    ui.browser.search.clear();
    ui.browser.selected[A_TEXTURE] = largest;
    TexturePreview& preview = renderer.texturePreview;
    FrameTimes loading = frames_while(editor, renderer, ui, target, [&] {
        return preview.name != textures[largest].name || !(preview.loaded || preview.failed);
    });
    char text[400];
    snprintf(text, sizeof text,
             "full texture %s (%d x %d %s, %.1f MB): reading work %.2f ms in all, slowest slice %.2f ms, texture "
             "made in %.2f ms (a frame of its own), the preview's shader compiled once in %.2f ms, slowest draw %.2f "
             "ms\n",
             textures[largest].name.c_str(), textures[largest].width, textures[largest].height,
             textures[largest].format.c_str(), textures[largest].bytes / 1048576.0, preview.readMs,
             preview.worstSliceMs, preview.createMs, preview.compileMs, preview.worstDrawMs);
    bench.text += text + loading.line("frames while it was read");
    count_worst(bench, loading);
}
static void bench_materials(Editor& editor, Renderer& renderer, MediaBench& bench) {
    FrameTimes making, drawing;
    Orbit orbit;
    ModelPreview& preview = renderer.materialPreview;
    const std::vector<Asset>& materials = editor.assets.assets[A_MATERIAL];
    for (size_t index = 0; index < materials.size(); index += kMaterialStep) {
        auto started = std::chrono::steady_clock::now();
        material_preview_show(editor.vfs, renderer, preview, materials[index].name, MS_SPHERE);
        making.milliseconds.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        frame_shape(orbit, preview.model, MS_SPHERE);
        preview_draw(renderer, preview, orbit, PreviewOptions{}, studio_light(PB_GREY), 512);
        renderer.ctx->Flush();
        drawing.milliseconds.push_back(preview.drawMs);
    }
    bench.text += making.line("material preview made (material and textures loaded)") +
                  drawing.line("material preview drawn (CPU, 512 px)");
}
static void bench_waveforms(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                            MediaBench& bench) {
    ui.browser.tab = A_SOUND;
    ui.browser.tabsReady = false;
    float rowHeight = ImGui::GetTextLineHeightWithSpacing();
    for (int pass = 0; pass < 2; pass++) {
        FrameTimes scrolling;
        for (int row = 0; row < kSoundRows; row += kSoundRowsPerFrame) {
            ui.browser.scrollRequest = row * rowHeight;
            scrolling.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
        }
        FrameTimes finishing =
            frames_while(editor, renderer, ui, target, [&] { return editor.waves.waiting > 0; }, 20000);
        const WaveStats& stats = editor.waves.stats;
        char text[300];
        snprintf(text, sizeof text,
                 "waveforms %s: decoded %d (work per sound mean %.2f ms, worst %.2f ms, slowest slice %.2f ms), read "
                 "from disk %d, without audio %d\n",
                 pass ? "again" : "the first time", stats.decoded, stats.decoded ? stats.decodeMs / stats.decoded : 0,
                 stats.worstDecodeMs, stats.worstSliceMs, stats.fromDisk, stats.none);
        bench.text +=
            text + scrolling.line("scrolling the sound list") + finishing.line("frames until the last waveform");
        count_worst(bench, scrolling);
        count_worst(bench, finishing);
        editor.waves.writer.wait();
        wave_clear(editor.waves);
    }
}

int cli_media_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    fs::path data = args.out.parent_path() / "media_bench_data";
    std::error_code ignored;
    fs::remove_all(data, ignored);
    editor.settings.workspaces = {Workspace{"bench", editor.settings.game069.u8string(), "", "", data.u8string()}};
    editor.settings.wsOpen = 0;
    open_library(editor);  // as opening a game folder does
    start_offscreen_ui(editor, renderer, ui);
    BenchTarget target = make_bench_target(renderer);
    ui.browser.shown = true;
    MediaBench bench;
    bench.text = "textures, materials, sounds: " + std::to_string(kBenchTargetWidth) + " x " +
                 std::to_string(kBenchTargetHeight) + ", map " + args.project + "\n";
    FrameTimes indexing = frames_while(editor, renderer, ui, target, [&] { return editor.assets.stage != IX_DONE; });
    char text[200];
    snprintf(text, sizeof text, "index from nothing: %.0f ms of work in %d slices, slowest %.2f ms\n",
             editor.assets.buildMs, editor.assets.slices, editor.assets.worstSliceMs);
    bench.text += text + indexing.line("frames while indexing");
    bench_textures(editor, renderer, ui, target, bench);
    bench_full_texture(editor, renderer, ui, target, bench);
    bench_materials(editor, renderer, bench);
    bench_waveforms(editor, renderer, ui, target, bench);
    bool fast = bench.worstFrameMs <= 20;
    bench.text += fast ? "OK: no scrolling, loading or waveform frame over 20 ms\n"
                       : "SLOW: a scrolling, loading or waveform frame took over 20 ms\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(bench.text.data(), 1, bench.text.size(), file);
        fclose(file);
    }
    return fast ? 0 : 1;
}
