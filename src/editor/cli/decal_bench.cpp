// Headless --decal-bench: the decal pass's cost (frames with decals on vs off) in the 3D and top views.
#include "cli/cli.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/project.h"
#include "render/capture.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/viewport.h"

static constexpr int kMeasuredFrames = 40;

// The decal with the most decals within 12 m (144 = 12 squared); -1 when the map has none.
static int busiest_decal(Project& project) {
    std::vector<std::pair<int, XMFLOAT3>> decals;
    if (const bc::Node* clients = list_node(project, L_CLIENT))
        for (int index = 0; index < (int)clients->kids.size(); index++)
            if (gets(&clients->kids[index], "game_object_type") == "decal") {
                XMFLOAT3 position{0, 0, 0};
                getv(&clients->kids[index], "position", &position.x);
                decals.push_back({index, position});
            }
    int best = -1, bestCount = -1;
    for (const auto& [index, position] : decals) {
        int count = 0;
        for (const auto& other : decals) {
            float dx = other.second.x - position.x, dz = other.second.z - position.z;
            count += dx * dx + dz * dz < 144;
        }
        if (count > bestCount) {
            best = index;
            bestCount = count;
        }
    }
    return best;
}
static void draw_and_wait(Editor& editor, Renderer& renderer, UiState& ui, const ScenePicture& picture) {
    render_scene(editor, renderer, ui, picture.width, picture.height, picture.rtv, picture.depth);
    renderer.ctx->End(picture.done);
    while (renderer.ctx->GetData(picture.done, nullptr, 0, 0) != S_OK)
        std::this_thread::yield();
}
static std::string measure(Editor& editor, Renderer& renderer, UiState& ui, const ScenePicture& picture,
                           const char* view) {
    FrameTimes with, without;
    double cpuMs = 0;
    for (int pass = 0; pass < 2; pass++) {
        renderer.view.decals = pass == 0;
        draw_and_wait(editor, renderer, ui, picture);  // warm-up: shaders, materials, textures
        for (int frame = 0; frame < kMeasuredFrames; frame++) {
            auto started = std::chrono::steady_clock::now();
            draw_and_wait(editor, renderer, ui, picture);
            double milliseconds =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            (pass == 0 ? with : without).milliseconds.push_back(milliseconds);
            cpuMs = std::max(cpuMs, pass == 0 ? renderer.decals.cpuMs : 0.0);
        }
    }
    renderer.view.decals = true;
    draw_and_wait(editor, renderer, ui, picture);
    char text[200];
    snprintf(text, sizeof text, "%s: %d decals in view, %d drawn, the pass's CPU part worst %.2f ms\n", view,
             renderer.decals.visible, renderer.decals.drawn, cpuMs);
    return text + with.line("  frames with decals") + without.line("  frames without decals");
}

int cli_decal_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    ScenePicture picture = make_scene_picture(renderer, kBenchTargetWidth, kBenchTargetHeight);
    std::string report = args.project + ", " + std::to_string(kBenchTargetWidth) + " x " +
                         std::to_string(kBenchTargetHeight) + ", " + std::to_string(kMeasuredFrames) +
                         " frames each (the scene drawn and the GPU waited for)\n";
    editor.sel = {L_CLIENT, busiest_decal(editor.project)};
    frame_selection(editor, renderer);
    editor.sel = {};
    report += measure(editor, renderer, ui, picture, "3D view at the busiest decal");
    renderer.top = true;
    renderer.topCenter = {(editor.project.bmin.x + editor.project.bmax.x) / 2,
                          (editor.project.bmin.z + editor.project.bmax.z) / 2};
    renderer.topSize =
        std::max(editor.project.bmax.x - editor.project.bmin.x, editor.project.bmax.z - editor.project.bmin.z);
    report += measure(editor, renderer, ui, picture, "top view of the whole map");
    renderer.top = false;
    release_scene_picture(picture);
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return 0;
}
