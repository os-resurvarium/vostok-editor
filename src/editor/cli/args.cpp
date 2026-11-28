#include "cli/cli.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "project/pipeline.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "ui/ui.h"

struct ArgReader {
    int argc;
    LPWSTR* argv;
    int index;
    bool has(int count) const {
        return index + count < argc;
    }
    LPWSTR next() {
        return argv[++index];
    }
};

static bool parse_mode_option(Editor& editor, CliArgs& args, const std::wstring& arg, ArgReader& reader) {
    if ((arg == L"--shot" || arg == L"--selftest" || arg == L"--command-test" || arg == L"--browser-bench" ||
         arg == L"--browser-test" || arg == L"--outliner-test" || arg == L"--outliner-bench" ||
         arg == L"--prefab-test" || arg == L"--prefab-bench" || arg == L"--particle-test" ||
         arg == L"--particle-bench" || arg == L"--media-test" || arg == L"--media-bench" || arg == L"--workflow-test" ||
         arg == L"--workflow-bench" || arg == L"--autosave-test" || arg == L"--autosave-crash" ||
         arg == L"--autosave-recover" || arg == L"--decal-test" || arg == L"--decal-bench" || arg == L"--bake-test" ||
         arg == L"--window-test" || arg == L"--view-bench") &&
        reader.has(2)) {
        args.mode = narrow(arg);
        args.project = narrow(reader.next());
        args.out = reader.next();
    } else if ((arg == L"--particle-shots" || arg == L"--decal-shots") && reader.has(1)) {
        args.mode = narrow(arg);
        args.out = reader.next();
    } else if (arg == L"--inject" && reader.has(1)) {
        args.mode = "--inject";
        args.out = reader.next();
    } else if (arg == L"--live-test" && reader.has(2)) {
        args.mode = "--live-test";
        args.project = narrow(reader.next());
        editor.settings.workspaces = {Workspace{"live", editor.settings.game069.u8string(), "", narrow(reader.next())}};
        editor.settings.wsOpen = 0;
    } else if (arg == L"--import" && reader.has(3)) {  // --import <file> <model name> <report.txt>
        args.mode = "--import";
        args.impFile = reader.next();
        args.project = narrow(reader.next());
        args.out = reader.next();
    } else if (arg == L"--contact" && reader.has(2)) {
        args.mode = "--contact";
        args.contactList = reader.next();
        args.out = reader.next();
    } else
        return false;
    return true;
}

static void preview_options(PreviewOptions& options, const std::string& words) {
    std::istringstream list(words);
    std::string word;
    while (std::getline(list, word, ',')) {
        options.wireframe |= word == "wire";
        options.collision |= word == "collision";
        options.bounds |= word == "bounds";
        options.human |= word == "human";
        options.autoRotate &= word != "still";
        if (word == "sky" || word == "map")
            options.background = word == "sky" ? PB_SKY : PB_MAP;
        if (word.rfind("lod", 0) == 0)
            options.lod = atoi(word.c_str() + 3);
    }
}

static bool parse_shot_option(Editor& editor, Renderer& renderer, UiState& ui, CliArgs& args, const std::wstring& arg,
                              ArgReader& reader) {
    if (arg == L"--cam")
        while (reader.has(1) && args.camArgs.size() < 5)
            args.camArgs.push_back((float)_wtof(reader.next()));
    else if (arg == L"--sel" && reader.has(2)) {
        args.shotSel.list = _wtoi(reader.next());
        args.shotSel.index = _wtoi(reader.next());
    } else if (arg == L"--ui")
        args.shotUi = true;
    else if (arg == L"--gameview")
        args.shotGame = true;
    else if (arg == L"--frame")
        args.shotFrame = true;
    else if (arg == L"--preview" && reader.has(2)) {
        args.shotPreview = narrow(reader.next());
        args.shotTime = (float)_wtof(reader.next());
    } else if (arg == L"--sounds")
        ui.showSounds = true;
    else if (arg == L"--preview-show" && reader.has(1))
        preview_options(ui.browser.models.options, narrow(reader.next()));
    else if (arg == L"--browser" && reader.has(2)) {
        std::string tab = narrow(reader.next());
        for (int kind = 0; kind < A_KIND_COUNT; kind++)
            if (tab == asset_kind_word((AssetKind)kind) + std::string("s"))
                ui.browser.tab = kind;
        ui.browser.search = narrow(reader.next());
        ui.browser.shown = true;
    } else if (arg == L"--do" && reader.has(1))
        args.shotDo.push_back(narrow(reader.next()));
    else if (arg == L"--size" && reader.has(2)) {
        args.shotWidth = (UINT)std::clamp(_wtoi(reader.next()), 64, 8192);
        args.shotHeight = (UINT)std::clamp(_wtoi(reader.next()), 64, 8192);
    } else if (arg == L"--gizmo" && reader.has(1)) {
        std::wstring mode = reader.next();
        args.shotGizmo = mode == L"rotate" ? 1 : mode == L"scale" ? 2 : 0;
    } else if ((arg == L"--mouse" || arg == L"--click") && reader.has(2)) {
        CliArgs::MouseStep step;
        step.x = (float)_wtof(reader.next());
        step.y = (float)_wtof(reader.next());
        step.click = arg == L"--click";
        args.shotMouse.push_back(step);
    } else if (arg == L"--ui-scale" && reader.has(1)) {
        std::wstring scale = reader.next();
        args.uiScale = scale == L"auto" ? 0 : std::clamp((float)_wtof(scale.c_str()), 0.5f, 4.f);
    } else if (arg == L"--import-scale" && reader.has(1))
        ui.impOpt.scale = (float)_wtof(reader.next());
    else if (arg == L"--import-zup")
        ui.impOpt.zUp = true;
    else if (arg == L"--anomalies" && reader.has(1)) {  // state 0-3
        editor.anomalies.state = _wtoi(reader.next());
        renderer.fxWarm = 4;
        args.shotAnom = true;
        ui.showAnom = true;
    } else if (arg == L"--heightmap" && reader.has(1))
        args.heightCell = (float)_wtof(reader.next());
    else if (arg == L"--cols" && reader.has(1))
        args.contactCols = _wtoi(reader.next());
    else if (arg == L"--tile" && reader.has(1))
        args.contactTile = _wtoi(reader.next());
    else
        return false;
    return true;
}

static bool parse_view_option(Renderer& renderer, UiState& ui, const std::wstring& arg, ArgReader& reader) {
    if (arg == L"--gvk" && reader.has(1))
        renderer.gameView.exposureScale = (float)_wtof(reader.next());
    else if (arg == L"--gvsun" && reader.has(1))
        renderer.gameView.sun = (float)_wtof(reader.next());
    else if (arg == L"--gvfov" && reader.has(1))
        renderer.gameView.fovH = (float)_wtof(reader.next());
    else if (arg == L"--unlit")
        renderer.view.unlit = true;
    else if (arg == L"--plainlit")
        renderer.view.gameLook = false;
    else if (arg == L"--azoff" && reader.has(1))
        renderer.view.azOffset = (float)_wtof(reader.next());
    else if (arg == L"--flipblend")
        renderer.view.flipBlend = true;
    else if (arg == L"--noshadow")
        renderer.view.shadows = false;
    else if (arg == L"--nofoliage")
        renderer.view.foliage = false;
    else if (arg == L"--nodecals")
        renderer.view.decals = false;
    else if (arg == L"--debug")
        renderer.view.debug = true;
    else if (arg == L"--lightcheck") {
        renderer.view.lightCheck = true;
        ui.checkNow = true;
    } else if (arg == L"--top" && reader.has(3)) {
        renderer.top = true;
        renderer.topCenter = {(float)_wtof(reader.argv[reader.index + 1]), (float)_wtof(reader.argv[reader.index + 2])};
        renderer.topSize = (float)_wtof(reader.argv[reader.index + 3]);
        reader.index += 3;
        renderer.view.fog = false;
    } else
        return false;
    return true;
}

static bool parse_setting_option(Editor& editor, const std::wstring& arg, ArgReader& reader) {
    if (arg == L"--d3d-debug")
        editor.settings.d3dDebug = true;
    else if (arg == L"--game" && reader.has(1))
        editor.settings.game069 = reader.next();
    else if (arg == L"--tools" && reader.has(1)) {
        editor.settings.toolsDir = narrow(reader.next());
        editor.settings.toolsFromCli = true;
        apply_tools_dir(editor.settings);
    } else if (arg == L"--game047" && reader.has(1))
        editor.settings.game047 = reader.next();
    else if (arg == L"--env" && reader.has(1))
        editor.envOverrides.push_back(narrow(reader.next()));
    else if (arg == L"--overlay" && reader.has(1))
        editor.settings.overlay = reader.next();
    else if (arg == L"--settings" && reader.has(1)) {
        editor.settings.settingsFile = reader.next();
        editor.settings.settingsDir = editor.settings.settingsFile.parent_path();
    } else
        return false;
    return true;
}

// Every option has its own name, so the group order does not matter; unknown words are skipped.
void parse_command_line(Editor& editor, Renderer& renderer, UiState& ui, int argc, LPWSTR* argv, CliArgs& args) {
    ArgReader reader{argc, argv, 1};
    for (; reader.index < argc; reader.index++) {
        std::wstring arg = argv[reader.index];
        if (!parse_setting_option(editor, arg, reader) && !parse_mode_option(editor, args, arg, reader) &&
            !parse_shot_option(editor, renderer, ui, args, arg, reader))
            parse_view_option(renderer, ui, arg, reader);
    }
}
