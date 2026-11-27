// Headless --view-bench: the 3D view's shading modes' cost. The GPU time is measured apart: the map's many
// grass draws make the frame CPU bound, which hides what the pixel work costs.
#include "cli/cli.h"
#include "app/editor.h"
#include "project/project.h"
#include "render/capture.h"
#include "render/renderer.h"
#include "render/scene.h"

static constexpr int kViewFrames = 60;

struct GpuTimer {
    ID3D11Query *disjoint = nullptr, *begin = nullptr, *end = nullptr;
};

static double draw_view_and_wait(Editor& editor, Renderer& renderer, UiState& ui, const ScenePicture& picture,
                                 const GpuTimer& timer) {
    renderer.ctx->Begin(timer.disjoint);
    renderer.ctx->End(timer.begin);
    render_scene(editor, renderer, ui, picture.width, picture.height, picture.rtv, picture.depth);
    renderer.ctx->End(timer.end);
    renderer.ctx->End(timer.disjoint);
    renderer.ctx->End(picture.done);
    while (renderer.ctx->GetData(picture.done, nullptr, 0, 0) != S_OK)
        std::this_thread::yield();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    UINT64 begin = 0, end = 0;
    while (renderer.ctx->GetData(timer.disjoint, &clock, sizeof clock, 0) != S_OK)
        std::this_thread::yield();
    renderer.ctx->GetData(timer.begin, &begin, sizeof begin, 0);
    renderer.ctx->GetData(timer.end, &end, sizeof end, 0);
    return clock.Disjoint || !clock.Frequency ? 0 : (double)(end - begin) * 1000 / (double)clock.Frequency;
}

// Two warm-up frames first: shaders, materials, textures, exposure.
static std::string measure_shading(Editor& editor, Renderer& renderer, UiState& ui, const ScenePicture& picture,
                                   const GpuTimer& timer, const char* name) {
    FrameTimes frames, gpu;
    for (int frame = 0; frame < 2 + kViewFrames; frame++) {
        auto started = std::chrono::steady_clock::now();
        double gpuMilliseconds = draw_view_and_wait(editor, renderer, ui, picture, timer);
        if (frame < 2)
            continue;
        frames.milliseconds.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        gpu.milliseconds.push_back(gpuMilliseconds);
    }
    return frames.line((std::string(name) + ", frame").c_str()) + gpu.line((std::string(name) + ", GPU").c_str());
}

int cli_view_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    if (args.camArgs.size() == 5) {
        renderer.cam.pos = {args.camArgs[0], args.camArgs[1], args.camArgs[2]};
        renderer.cam.yaw = args.camArgs[3];
        renderer.cam.pitch = args.camArgs[4];
    }
    ScenePicture picture = make_scene_picture(renderer, args.shotWidth, args.shotHeight);
    GpuTimer timer;
    D3D11_QUERY_DESC queryDesc{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    renderer.dev->CreateQuery(&queryDesc, &timer.disjoint);
    queryDesc.Query = D3D11_QUERY_TIMESTAMP;
    renderer.dev->CreateQuery(&queryDesc, &timer.begin);
    renderer.dev->CreateQuery(&queryDesc, &timer.end);
    std::string report = args.project + ", " + std::to_string(args.shotWidth) + " x " +
                         std::to_string(args.shotHeight) + ", " + std::to_string(kViewFrames) +
                         " frames each (frame: the scene drawn and the GPU waited for; GPU: timestamp queries)\n";
    View keep = renderer.view;
    renderer.clockStopped = false;  // drawn as in the editor: "Lit (game)" reads its exposure one frame later
    renderer.view.unlit = false;
    renderer.view.gameLook = true;
    report += measure_shading(editor, renderer, ui, picture, timer, "lit (game)");
    renderer.view.gameLook = false;
    report += measure_shading(editor, renderer, ui, picture, timer, "lit");
    renderer.view.unlit = true;
    report += measure_shading(editor, renderer, ui, picture, timer, "unlit");
    renderer.view = keep;
    renderer.clockStopped = true;
    release(timer.end);
    release(timer.begin);
    release(timer.disjoint);
    release_scene_picture(picture);
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return 0;
}
