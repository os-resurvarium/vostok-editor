// Headless --particle-test: the asset browser's Particles tab on a real map, offscreen.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "browser/particle_preview.h"
#include "browser/thumbnails.h"
#include "core/nodes.h"
#include "project/effects.h"
#include "project/project.h"
#include "render/renderer.h"
#include "ui/ui.h"

// kDropped: no spot of the test map plays it yet, so the drop changes something.
static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static const char* const kSearch = "anomaly";
static const std::string kPreviewed = "fx/anomaly/gravity_anom_idle";
static const std::string kDropped = "fx/level_2_anomaly/stalactite_plasma";
static const std::string kWeaponEffect = "fx/weapons/ak_74";

struct ParticleTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
};

static void check(ParticleTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static bool frames_until(ParticleTest& test, const std::function<bool()>& done) {
    auto started = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - started < std::chrono::minutes(1))
        draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    return done();
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static bool undo_redo_exact(ParticleTest& test, const std::vector<uint8_t>& before) {
    std::vector<uint8_t> after = project_bytes(test.editor);
    undo(test.editor, test.renderer);
    bool undone = project_bytes(test.editor) == before;
    redo(test.editor, test.renderer);
    bool redone = project_bytes(test.editor) == after;
    return undone && redone;
}

static void test_tab(ParticleTest& test) {
    BrowserUi& browser = test.ui.browser;
    browser.shown = true;
    browser.tab = A_PARTICLE;
    browser.tabsReady = false;
    browser.search = kSearch;
    bool settled = frames_until(test, [&] {
        return test.editor.assets.stage == IX_DONE && !browser.rows.empty() && browser.tab == A_PARTICLE &&
               test.renderer.thumbs.waiting == 0;
    });
    int pictured = 0;
    for (int row : browser.rows)
        pictured += test.renderer.thumbs.memory.find(thumb_key(test.editor.assets.assets[A_PARTICLE][row]),
                                                     test.renderer.thumbs.frame) != nullptr;
    check(test, settled && pictured > 0,
          "Particles tab: " + std::to_string(test.editor.assets.assets[A_PARTICLE].size()) + " effects, \"" + kSearch +
              "\" shows " + std::to_string(browser.rows.size()) + ", the thumbnails on screen made");
}
static void test_preview(ParticleTest& test) {
    BrowserUi& browser = test.ui.browser;
    browser.search = "gravity_anom_idle";
    frames_until(test, [&] { return browser.rows.size() == 1; });
    browser.selected[A_PARTICLE] = browser.rows.empty() ? -1 : browser.rows[0];
    ParticlePreview& preview = test.renderer.particlePreview;
    bool shown = frames_until(test, [&] { return preview.name == kPreviewed && preview.drawn > 0; });
    browser.particles.playing = false;
    particle_preview_seek(preview, 2.f);
    int atTwo = fx_count(preview.run);
    FxRun fresh;
    fx_start(fresh, &preview.effect->fx, kPreviewSeed);
    fx_seek(fresh, 2.f);
    check(test, shown && atTwo > 0 && atTwo == fx_count(fresh),
          "preview of " + kPreviewed + ": paused and scrubbed to 2.00 s, " + std::to_string(atTwo) +
              " particles (a fresh run played to 2 s: " + std::to_string(fx_count(fresh)) + ")");
    particle_preview_play(preview, 0.5f, false);
    char played[64];
    snprintf(played, sizeof played, "played on to %.2f s", preview.run.time);
    bool playedOn = preview.run.time > 2.4f;
    particle_preview_seek(preview, 2.f);
    check(test, playedOn && fx_count(preview.run) == atTwo,
          std::string(played) + ", scrubbed back to 2.00 s: " + std::to_string(fx_count(preview.run)) +
              " particles again");
    draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    int drawnAll = preview.drawn;
    browser.particles.hidden.assign(browser.particles.hidden.size(), 1);
    draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    check(test, drawnAll > 0 && preview.drawn == 0,
          "drawn: " + std::to_string(drawnAll) + " particles, none with every emitter switched off");
    browser.particles.hidden.assign(browser.particles.hidden.size(), 0);
}
static void test_place(ParticleTest& test, XMFLOAT3 at) {
    Editor& editor = test.editor;
    std::vector<uint8_t> before = project_bytes(editor);
    float position[3] = {at.x, at.y, at.z};
    int placed = place_effect(editor, test.renderer, kPreviewed, position, "Place effect " + kPreviewed);
    const bc::Node* object = obj(editor.project, L_CLIENT, placed);
    float stored[3] = {0, 0, 0};
    getv(object, "position", stored);
    bool fields = object && gets(object, "game_object_type") == "particle" &&
                  gets(object, "particle_name") == kPreviewed && stored[0] == at.x && stored[2] == at.z;
    check(test,
          placed >= 0 && fields && last_command(editor) == "Place effect " + kPreviewed &&
              editor.sel == Sel{L_CLIENT, placed},
          "place effect: one command \"" + last_command(editor) + "\", a particle object naming it, selected");
    check(test, undo_redo_exact(test, before), "undo gives the bytes before, redo the bytes after");
}
static void test_drop(ParticleTest& test) {
    Editor& editor = test.editor;
    Anomalies& anomalies = editor.anomalies;
    anom_scan(editor.project, anomalies);
    if (anomalies.spots.empty()) {
        check(test, false, "the map has anomaly spots");
        return;
    }
    anomalies.state = 1;
    float position[3] = {0, 0, 0};
    getv(obj(editor.project, L_CLIENT, anomalies.spots[0].kinds[0].core), "position", position);
    std::vector<uint8_t> before = project_bytes(editor);
    XMVECTOR down = XMVectorSet(0, -1, 0, 0);
    EffectDrop onSpot = drop_effect(editor, test.renderer, kDropped,
                                    XMVectorSet(position[0] + 0.5f, position[1] + 50, position[2], 1), down);
    int spot = anomalies.spot;
    const bc::Node* core = spot >= 0 ? obj(editor.project, L_CLIENT, anomalies.spots[spot].kinds[0].core) : nullptr;
    check(test,
          onSpot == DROP_SPOT && gets(core, "damage_anomaly_particle") == kDropped &&
              last_command(editor) == "Set anomaly particle",
          "dropped on an anomaly spot: its core plays " + kDropped + " when active (\"" + last_command(editor) + "\")");
    check(test, undo_redo_exact(test, before), "undo gives the bytes before, redo the bytes after");
    size_t clients = list_node(editor.project, L_CLIENT)->kids.size();
    EffectDrop beside = DROP_NONE;
    for (float away = 30; away < 300 && beside == DROP_NONE; away += 30) {
        XMVECTOR from = XMVectorSet(position[0] + away, position[1] + 80, position[2] + away, 1);
        if (anom_spot_at(editor.project, anomalies, {position[0] + away, 0, position[2] + away}) < 0)
            beside = drop_effect(editor, test.renderer, kDropped, from, down);
    }
    check(test, beside == DROP_PLACED && list_node(editor.project, L_CLIENT)->kids.size() == clients + 1,
          "dropped away from every spot: a particle object placed");
}
static void test_uses(ParticleTest& test) {
    std::vector<Sel> uses = objects_naming(test.editor.project, kDropped);
    check(test, uses.size() >= 2, "uses of " + kDropped + " in the map: " + std::to_string(uses.size()) + " objects");
    std::map<std::string, std::vector<std::string>> weapons = weapon_effects(test.editor.vfs);
    size_t owners = weapons.count(kWeaponEffect) ? weapons[kWeaponEffect].size() : 0;
    check(test, owners > 0,
          kWeaponEffect + " named by " + std::to_string(owners) + " weapons and modules (" +
              std::to_string(weapons.size()) + " effects named in gameplay/game.options)");
}

int cli_particle_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    ParticleTest test{editor, renderer, ui};
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    check(test, opened, "open " + args.project);
    if (opened) {
        editor.settings.workspaces = {
            Workspace{"offscreen check", editor.settings.game069.u8string(), editor.settings.game047.u8string()}};
        editor.settings.wsOpen = 0;
        start_offscreen_ui(editor, renderer, ui);
        test_tab(test);
        test_preview(test);
        XMFLOAT3 centre = renderer.cam.pos;
        test_place(test, {roundf(centre.x), roundf(centre.y), roundf(centre.z)});
        test_drop(test);
        test_uses(test);
        ui.browser.search = kSearch;
        frames_until(test, [&] { return renderer.thumbs.waiting == 0 && ui.browser.rows.size() > 1; });
        draw_ui_frames(editor, renderer, ui, kTestWidth, kTestHeight);
        fs::path picture = args.out;
        picture += ".bmp";
        write_ui_picture(renderer, picture, kTestWidth, kTestHeight);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
