#include "cli/cli.h"
#include "game/model_read.h"
#include "ui/ui.h"

// --import <file> <model name> <report.txt>: imports a model into the overlay.
int cli_import(Editor& editor, Renderer& renderer, const UiState& ui, const CliArgs& args) {
    auto& project = args.project;
    auto& out = args.out;
    auto& impFile = args.impFile;
    auto& vfsOk = args.vfsOk;
    auto& err = args.err;
    bool ok = false;
    std::string report = vfsOk ? imp_run(editor, renderer, impFile, project, ui.impOpt, ok) : "game archives: " + err;
    if (FILE* file = _wfopen(out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return ok ? 0 : 1;
}
