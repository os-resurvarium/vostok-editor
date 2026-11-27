// Headless --workflow-bench: the command palette's search and an autosave on a map.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "project/autosave.h"
#include "project/project.h"
#include "ui/ui.h"

static const char* const kQueries[] = {"a", "barrel", "tin can", "props garbage wall", "t:model wall", "save"};
static const int kSearchRuns = 10;
static const int kAutosaves = 5;

static std::string bench_palette(Editor& editor, Renderer& renderer, UiState& ui) {
    size_t assets = 0;
    for (const std::vector<Asset>& kind : editor.assets.assets)
        assets += kind.size();
    std::string text = "palette over " + std::to_string(assets) + " assets, " +
                       std::to_string(ui.commands.commands.size()) + " commands, " +
                       std::to_string(editor.project.inst.size()) + " objects\n";
    for (const char* query : kQueries) {
        FrameTimes times;
        size_t found = 0;
        for (int run = 0; run < kSearchRuns; run++) {
            auto started = std::chrono::steady_clock::now();
            found = palette_results(editor, renderer, ui, query, 200).size();
            times.milliseconds.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
        text += times.line(("  search \"" + std::string(query) + "\" (" + std::to_string(found) + " shown)").c_str());
    }
    return text;
}
static std::string bench_autosave(Editor& editor, Renderer& renderer, const fs::path& folder) {
    editor.settings.overlay = folder / "overlay";
    editor.settings.autosaveKeep = 2;
    FrameTimes copies, writes;
    size_t bytes = 0;
    for (int save = 0; save < kAutosaves; save++) {
        set_property(editor, renderer, L_VISUAL, save, "position", std::to_string(save) + ",50,0");
        autosave_now(editor);
        autosave_wait(editor.autosaver);
        copies.milliseconds.push_back(editor.autosaver.copyMs);
        writes.milliseconds.push_back(editor.autosaver.writeMs);
        bytes = editor.autosaver.bytes;
    }
    char text[120];
    snprintf(text, sizeof text, "autosave of %s: %.1f MB\n", editor.project.name.c_str(), bytes / 1048576.0);
    return text + copies.line("  in the frame (tree copied)") + writes.line("  on its thread (bytes, file, rotation)");
}

int cli_workflow_bench(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    start_offscreen_ui(editor, renderer, ui);
    ensure_commands(editor, ui);
    while (!index_step(editor.assets, editor.vfs, deadline_in(1000))) {
    }
    std::string report = "workflow tools, map " + args.project + "\n" + bench_palette(editor, renderer, ui) +
                         bench_autosave(editor, renderer, args.out.parent_path() / "workflow_bench_data");
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return 0;
}
