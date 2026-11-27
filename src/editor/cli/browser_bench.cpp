// Headless mode --browser-bench: the asset browser's frame times, measured offscreen with the whole editor UI.
#include "cli/cli.h"
#include "app/editor.h"
#include "browser/thumbnails.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/renderer.h"
#include "ui/ui.h"

// At least this many tiles: the game's models repeat when it has fewer.
static const size_t kBenchTiles = 10000;

BenchTarget make_bench_target(Renderer& renderer) {
    BenchTarget target;
    D3D11_TEXTURE2D_DESC desc{kBenchTargetWidth,   kBenchTargetHeight,       1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                              D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    renderer.dev->CreateTexture2D(&desc, nullptr, &target.texture);
    renderer.dev->CreateRenderTargetView(target.texture, nullptr, &target.rtv);
    D3D11_QUERY_DESC queryDesc{D3D11_QUERY_EVENT, 0};
    renderer.dev->CreateQuery(&queryDesc, &target.done);
    return target;
}
double bench_frame(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target) {
    auto started = std::chrono::steady_clock::now();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::GetIO().DisplaySize = ImVec2((float)kBenchTargetWidth, (float)kBenchTargetHeight);
    ImGui::GetIO().DeltaTime = 1.f / 60;
    ImGui::NewFrame();
    draw_ui(editor, renderer, ui);
    ImGui::Render();
    float clearColor[4] = {0.08f, 0.08f, 0.1f, 1};
    renderer.ctx->ClearRenderTargetView(target.rtv, clearColor);
    renderer.ctx->OMSetRenderTargets(1, &target.rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    renderer.ctx->End(target.done);
    while (renderer.ctx->GetData(target.done, nullptr, 0, 0) != S_OK)
        std::this_thread::yield();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
FrameTimes scroll_through(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target) {
    FrameTimes times;
    float rowHeight = ui.browser.tileSize + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
    int rows = ((int)ui.browser.rows.size() + ui.browser.columns - 1) / std::max(1, ui.browser.columns);
    for (int row = 0; row <= rows; row++) {
        ui.browser.scrollRequest = row * rowHeight;
        times.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    }
    return times;
}
static std::pair<int, uint64_t> folder_size(const fs::path& folder) {
    std::pair<int, uint64_t> total{0, 0};
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::end(it); it.increment(error))
        if (it->is_regular_file(error)) {
            total.first++;
            total.second += it->file_size(error);
        }
    return total;
}
std::string thumb_lines(const ThumbCache& thumbs) {
    const ThumbStats& stats = thumbs.stats;
    char text[400];
    snprintf(text, sizeof text,
             "  thumbnails rendered: %d (mean %.2f ms, worst %.2f ms), read from disk: %d (on the reader thread: "
             "mean %.3f ms, worst %.2f ms), without a picture: %d\n",
             stats.rendered, stats.rendered ? stats.renderMs / stats.rendered : 0, stats.worstRenderMs, stats.fromDisk,
             stats.fromDisk ? stats.diskMs / stats.fromDisk : 0, stats.worstDiskMs, stats.none);
    return text;
}

struct BenchReport {
    std::string text;
    double worstFrameMs = 0;
};
static void bench_index(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                        BenchReport& report) {
    FrameTimes indexing;
    while (editor.assets.stage != IX_DONE && indexing.milliseconds.size() < 100000)
        indexing.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    char text[300];
    snprintf(text, sizeof text,
             "index: %d models, %d particles, %d textures, %d sounds in %.0f ms of work over %d slices (worst slice "
             "%.2f ms); use counts of the map %.2f ms\n",
             (int)editor.assets.assets[A_MODEL].size(), (int)editor.assets.assets[A_PARTICLE].size(),
             (int)editor.assets.assets[A_TEXTURE].size(), (int)editor.assets.assets[A_SOUND].size(),
             editor.assets.buildMs, editor.assets.slices, editor.assets.worstSliceMs, ui.browser.usesMs);
    report.text += text + indexing.line("frames while indexing");
}
// Scrolls twice: thumbnails rendered, then read from the disk cache; returns the game's model count.
static size_t bench_scroll(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                           const fs::path& data, BenchReport& report) {
    std::vector<Asset>& models = editor.assets.assets[A_MODEL];
    size_t gameModels = models.size();
    for (size_t copy = 0; gameModels && models.size() < kBenchTiles; copy++)
        models.push_back(models[copy % gameModels]);
    ui.browser.rowsFor.clear();
    bench_frame(editor, renderer, ui, target);
    report.text += "Models tab: " + std::to_string(ui.browser.rows.size()) + " tiles (" + std::to_string(gameModels) +
                   " models of the game, repeated), " + std::to_string(ui.browser.columns) + " columns\n";
    FrameTimes cold = scroll_through(editor, renderer, ui, target);
    report.text += cold.line("scrolling, thumbnails rendered") + thumb_lines(renderer.thumbs);
    renderer.thumbs.writer.wait();
    thumb_clear(renderer);
    FrameTimes warm = scroll_through(editor, renderer, ui, target);
    report.text += warm.line("scrolling, thumbnails from the disk cache") + thumb_lines(renderer.thumbs);
    renderer.thumbs.writer.wait();
    std::pair<int, uint64_t> disk = folder_size(data / "cache" / "thumbs");
    char text[300];
    snprintf(text, sizeof text,
             "memory cache: %d of %d thumbnails (at most %.1f MB of video memory); disk cache: %d files, %.1f MB\n",
             (int)renderer.thumbs.memory.size(), (int)renderer.thumbs.memory.capacity(), kThumbCapacity * 10.9 / 1024,
             disk.first, disk.second / 1048576.0);
    report.text += text;
    for (const FrameTimes* times : {&cold, &warm})
        for (double milliseconds : times->milliseconds)
            report.worstFrameMs = std::max(report.worstFrameMs, milliseconds);
    return gameModels;
}
// The biggest model's preview loading, then turning with every overlay; these frames count too.
static void bench_preview(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target, size_t gameModels,
                          BenchReport& report) {
    const std::vector<Asset>& models = editor.assets.assets[A_MODEL];
    int biggest = 0;
    for (int index = 0; index < (int)gameModels; index++)
        if (models[index].triangles > models[biggest].triangles)
            biggest = index;
    ui.browser.selected[A_MODEL] = biggest;
    ModelPane& pane = ui.browser.models;
    pane.options.wireframe = true;
    pane.options.collision = true;
    pane.options.bounds = true;
    pane.options.human = true;
    FrameTimes loading, turning;
    while ((!renderer.preview.loaded || !pane.info.done) && loading.milliseconds.size() < 10000)
        loading.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    renderer.preview.worstDrawMs = 0;
    for (int frame = 0; frame < 300; frame++) {
        pane.orbit.yaw += 0.01f;  // the render clock stands still in headless runs: turn by hand
        turning.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    }
    char text[300];
    snprintf(text, sizeof text, "preview of %s (%d triangles): loaded in %d frames (worst loading step %.2f ms)\n",
             models[biggest].name.c_str(), models[biggest].triangles, (int)loading.milliseconds.size(),
             renderer.preview.worstLoadMs);
    report.text += text + loading.line("frames while the preview loads");
    snprintf(text, sizeof text, "  drawing the preview with every overlay: worst %.2f ms of the frame (CPU)\n",
             renderer.preview.worstDrawMs);
    report.text += turning.line("frames with the preview turning") + text;
    for (const FrameTimes* times : {&loading, &turning})
        for (double milliseconds : times->milliseconds)
            report.worstFrameMs = std::max(report.worstFrameMs, milliseconds);
}
// Built on its own thread meanwhile; then again from its cache file, as at the next start.
static void bench_map_uses(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                           BenchReport& report) {
    while (!editor.mapUses.ready())
        bench_frame(editor, renderer, ui, target);
    double firstSeconds = editor.mapUses.build_seconds();
    editor.mapUses.stop();  // the browser starts it again: from the cache file now
    FrameTimes again;
    while (!editor.mapUses.ready())
        again.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    char text[300];
    snprintf(text, sizeof text,
             "cross-map index: %d maps in %.1f s on its own thread (while the tiles scrolled), again from its cache "
             "file %.2f s\n",
             editor.mapUses.map_count(), firstSeconds, editor.mapUses.build_seconds());
    report.text += text + again.line("frames while the cross-map index reads its cache");
}
static void bench_index_again(Editor& editor, Renderer& renderer, UiState& ui, const BenchTarget& target,
                              BenchReport& report) {
    index_restart(editor.assets);
    FrameTimes again;
    while (editor.assets.stage != IX_DONE && again.milliseconds.size() < 100000)
        again.milliseconds.push_back(bench_frame(editor, renderer, ui, target));
    char text[300];
    snprintf(text, sizeof text,
             "index again (metadata from its cache file): %.0f ms of work over %d slices (worst slice %.2f ms)\n",
             editor.assets.buildMs, editor.assets.slices, editor.assets.worstSliceMs);
    report.text += text + again.line("frames while indexing again");
}

int cli_browser_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    fs::path data = args.out.parent_path() / "browser_bench_data";
    std::error_code ignored;
    fs::remove_all(data, ignored);
    editor.settings.workspaces = {Workspace{"bench", editor.settings.game069.u8string(), "", "", data.u8string()}};
    editor.settings.wsOpen = 0;
    start_offscreen_ui(editor, renderer, ui);
    BenchTarget target = make_bench_target(renderer);
    ui.browser.shown = true;
    BenchReport report;
    report.text = "asset browser, " + std::to_string(kBenchTargetWidth) + " x " + std::to_string(kBenchTargetHeight) +
                  ", map " + args.project + ", tiles " + std::to_string(ui.browser.tileSize) + " px\n";
    bench_index(editor, renderer, ui, target, report);
    size_t gameModels = bench_scroll(editor, renderer, ui, target, data, report);
    bench_preview(editor, renderer, ui, target, gameModels, report);
    bench_map_uses(editor, renderer, ui, target, report);
    bench_index_again(editor, renderer, ui, target, report);
    bool fast = report.worstFrameMs <= 20;
    report.text += fast ? "OK: no scrolling or preview frame over 20 ms\n"
                        : "SLOW: a scrolling or preview frame took over 20 ms\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.text.data(), 1, report.text.size(), file);
        fclose(file);
    }
    return fast ? 0 : 1;
}
