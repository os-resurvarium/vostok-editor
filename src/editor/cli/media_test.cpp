// Headless --media-test: the asset browser's Textures, Materials and Sounds tabs on a real map, offscreen, muted.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "browser/material_preview.h"
#include "browser/texture_preview.h"
#include "core/nodes.h"
#include "project/project.h"
#include "project/sound_emitters.h"
#include "render/capture.h"
#include "render/renderer.h"
#include "tools/picking.h"
#include "ui/ui.h"

// kTexture: a decal with transparent parts; kSound: a single sound with a falloff preset.
static constexpr UINT kTestWidth = 1280;
static constexpr UINT kTestHeight = 720;
static constexpr int kPicture = 192;
static const std::string kTexture = "character/human/decal/7_38";
static const std::string kSound = "ambient/campfire/campfire";
static const std::string kOtherSound = "ambient/campfire/fireplace";

struct MediaTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string report;
    bool ok = true;
    std::vector<std::vector<uint8_t>> pictures;
};

static void check(MediaTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static bool frames_until(MediaTest& test, const std::function<bool()>& done) {
    auto started = std::chrono::steady_clock::now();
    while (!done() && std::chrono::steady_clock::now() - started < std::chrono::minutes(1))
        draw_ui_frames(test.editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
    return done();
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static bool undo_redo_exact(MediaTest& test, const std::vector<uint8_t>& before) {
    std::vector<uint8_t> after = project_bytes(test.editor);
    undo(test.editor, test.renderer);
    bool undone = project_bytes(test.editor) == before;
    redo(test.editor, test.renderer);
    bool redone = project_bytes(test.editor) == after;
    return undone && redone;
}
static std::string two(double number) {
    char text[32];
    snprintf(text, sizeof text, "%.2f", number);
    return text;
}

static std::vector<uint8_t> texture_picture(MediaTest& test, const TextureView& view) {
    TexturePreview& preview = test.renderer.texturePreview;
    texture_preview_draw(test.editor.log, test.renderer, preview, view, kPicture);
    return read_rgba(test.renderer, preview.target.texture, kPicture, kPicture);
}
static bool all_grey(const std::vector<uint8_t>& rgba) {
    for (size_t at = 0; at + 3 < rgba.size(); at += 4)
        if (rgba[at] != rgba[at + 1] || rgba[at] != rgba[at + 2])
            return false;
    return true;
}
static int differing(const std::vector<uint8_t>& first, const std::vector<uint8_t>& second, int tolerance = 2) {
    int count = 0;
    for (size_t at = 0; at + 3 < first.size() && at + 3 < second.size(); at += 4)
        for (int channel = 0; channel < 3; channel++)
            if (abs(first[at + channel] - second[at + channel]) > tolerance) {
                count++;
                break;
            }
    return count;
}
static bool thirds_equal(const std::vector<uint8_t>& rgba) {
    int third = kPicture / 3;
    for (int row = 0; row < kPicture; row++)
        for (int column = 0; column < third; column++)
            for (int channel = 0; channel < 3; channel++) {
                int left = rgba[((size_t)row * kPicture + column) * 4 + channel];
                int middle = rgba[((size_t)row * kPicture + column + third) * 4 + channel];
                if (abs(left - middle) > 2)
                    return false;
            }
    return true;
}
static void test_textures(MediaTest& test) {
    BrowserUi& browser = test.ui.browser;
    browser_find(browser, A_TEXTURE, kTexture);
    TexturePreview& preview = test.renderer.texturePreview;
    bool loaded = frames_until(test, [&] { return preview.name == kTexture && (preview.loaded || preview.failed); });
    const Asset* asset = find_asset(test.editor.assets, A_TEXTURE, kTexture);
    const DdsInfo& info = preview.info;
    check(test,
          loaded && preview.loaded && asset && (int)info.width == asset->width && info.formatName == asset->format &&
              info.mips >= 1 && (int)info.mips <= mip_levels(info.width, info.height),
          kTexture + ": " + std::to_string(info.width) + " x " + std::to_string(info.height) + " " + info.formatName +
              ", " + std::to_string(info.mips) + " mip levels, read whole a part per frame");
    TextureView view;
    std::vector<uint8_t> colour = texture_picture(test, view);
    view.alphaChecker = false;
    std::vector<uint8_t> opaque = texture_picture(test, view);
    view.channel = TC_RED;
    std::vector<uint8_t> red = texture_picture(test, view);
    view.channel = TC_ALPHA;
    std::vector<uint8_t> alpha = texture_picture(test, view);
    check(test, differing(colour, opaque) > 0, "RGB: the checkerboard shows through the transparent parts");
    check(test, all_grey(red) && all_grey(alpha) && differing(red, alpha) > 0,
          "R and A: each a grey picture, and they differ");
    view = TextureView{};
    view.mip = 3;
    std::vector<uint8_t> mip = texture_picture(test, view);
    check(test, differing(colour, mip) > 0, "mip level 3: another picture than level 0");
    view = TextureView{};
    view.tiled = true;
    view.alphaChecker = false;
    std::vector<uint8_t> tiled = texture_picture(test, view);
    check(test, thirds_equal(tiled), "3x3 tiles: the left third equals the middle third");
    view = TextureView{};
    texture_view_zoom(view, 4, 0.5f, 0.5f, (int)info.width, (int)info.height);
    check(test, view.zoom > 2.4f && fabsf(view.panX) < 1e-5f && fabsf(view.panY) < 1e-5f,
          "zoom about the centre: zoom " + two(view.zoom) + ", the centre stays");
    test.pictures.insert(test.pictures.end(), {colour, red, alpha, mip, tiled});
}

static std::string a_used_material(MediaTest& test) {
    for (const Inst& inst : test.editor.project.inst)
        if (inst.list == L_VISUAL)
            if (const Asset* model = find_asset(test.editor.assets, A_MODEL, inst.label))
                if (!model->materials.empty() && !is_ground_model(model->name))
                    return model->materials[0];
    return "";
}
static void test_material(MediaTest& test) {
    std::string name = a_used_material(test);
    BrowserUi& browser = test.ui.browser;
    browser_find(browser, A_MATERIAL, name);
    ModelPreview& preview = test.renderer.materialPreview;
    bool shown = frames_until(test, [&] { return preview.name.find(name + "#") != std::string::npos; });
    const Asset* asset = find_asset(test.editor.assets, A_MATERIAL, name);
    const Material* material = preview.model.surfaces.empty() ? nullptr : preview.model.surfaces[0].mat;
    check(test, shown && asset && material && material->albedo && !asset->textures.empty(),
          "material " + name + ": " + (asset ? asset->stage : "?") + ", " +
              std::to_string(asset ? asset->textures.size() : 0) + " textures, albedo loaded on the sphere");
    PreviewLight light = studio_light(PB_GREY);
    Orbit orbit;
    for (MaterialShape shape : {MS_SPHERE, MS_CUBE, MS_PLANE}) {
        material_preview_show(test.editor.vfs, test.renderer, preview, name, shape);
        frame_shape(orbit, preview.model, shape);
        preview_draw(test.renderer, preview, orbit, PreviewOptions{}, light, kPicture);
        std::vector<uint8_t> picture = read_rgba(test.renderer, preview.target.texture, kPicture, kPicture);
        size_t centre = ((size_t)kPicture / 2 * kPicture + kPicture / 2) * 4;
        bool drawn = picture[centre] != picture[0] || picture[centre + 1] != picture[1];
        check(test, preview.model.surfaces.size() == 1 && drawn,
              std::string(shape_word(shape)) + ": one surface, drawn in the middle of the picture");
        test.pictures.push_back(picture);
    }
    if (!asset)
        return;
    const AssetUses& uses = asset_uses(test.editor, browser.materials.uses, *asset);
    check(test, !uses.models.empty() && !uses.map.objects.empty(),
          "uses: " + std::to_string(uses.models.size()) + " models, " + std::to_string(uses.map.objects.size()) +
              " meshes of this map (" + std::to_string(uses.map.terrain) + " terrain)");
}

static void test_sound_list(MediaTest& test) {
    BrowserUi& browser = test.ui.browser;
    browser_find(browser, A_SOUND, kSound);
    frames_until(test, [&] { return browser.tab == A_SOUND && browser.findName.empty(); });
    const Asset* asset = find_asset(test.editor.assets, A_SOUND, kSound);
    OggStream stream;
    std::vector<uint8_t> bytes;
    bool decoded = asset && test.editor.vfs.read(asset->audio, bytes) && stream.open(std::move(bytes));
    std::vector<short> whole, part;
    while (decoded && stream.decode(part, 65536) > 0)
        whole.insert(whole.end(), part.begin(), part.end());
    double seconds = decoded ? (double)(whole.size() / stream.channels()) / stream.rate() : 0;
    check(test,
          decoded && test.ui.browser.tileSize == kListTileSize && fabs(asset->seconds - seconds) < 0.01 &&
              asset->channels == stream.channels(),
          kSound + " in the list: " + two(asset ? asset->seconds : 0) + " s (decoded: " + two(seconds) + " s), " +
              std::to_string(asset ? asset->channels : 0) + " channels");
    WaveCache& waves = test.editor.waves;
    const std::vector<WavePeak>* peaks = nullptr;
    frames_until(test, [&] { return asset && (peaks = wave_find(waves, test.editor.vfs, *asset)) != nullptr; });
    std::vector<WavePeak> expected =
        decoded ? waveform_peaks(whole.data(), whole.size() / stream.channels(), stream.channels())
                : std::vector<WavePeak>{};
    bool same = peaks && peaks->size() == expected.size() && wave_encode(*peaks) == wave_encode(expected) &&
                waves.stats.decoded > 0;
    check(test, same,
          "waveform: " + std::to_string(peaks ? peaks->size() : 0) +
              " columns, equal to the whole sound's, decoded a part per frame");
    waves.writer.wait();
    wave_clear(waves);
    frames_until(test, [&] { return (peaks = wave_find(waves, test.editor.vfs, *asset)) != nullptr; });
    check(test, peaks && wave_encode(*peaks) == wave_encode(expected) && waves.stats.fromDisk == 1,
          "waveform read back from the disk cache, unchanged");
    bool played = snd_play(test.editor.vfs, test.editor.log, test.editor.sounds, kSound, true);
    check(test, played && !test.editor.sounds.player.engine && test.editor.sounds.playing == kSound,
          "played muted: no audio device opened in a headless run");
}
static void ray_down(XMFLOAT3 at, XMVECTOR& origin, XMVECTOR& direction) {
    origin = XMVectorSet(at.x, at.y + 60, at.z, 1);
    direction = XMVectorSet(0, -1, 0, 0);
}
static int test_emitters(MediaTest& test, XMFLOAT3 at) {
    Editor& editor = test.editor;
    XMVECTOR origin, direction;
    ray_down(at, origin, direction);
    std::vector<uint8_t> before = project_bytes(editor);
    SoundDrop placed = drop_sound(editor, test.renderer, kSound, origin, direction);
    int index = editor.sel.index;
    const bc::Node* emitter = obj(editor.project, L_CLIENT, index);
    check(test,
          placed == SOUND_DROP_PLACED && gets(emitter, "game_object_type") == "object_sound" &&
              gets(emitter, "sound_name") == kSound && getf(emitter, "resource_id", 0) == 256 &&
              last_command(editor) == "Drag in " + kSound,
          "dropped on the ground: an emitter of " + kSound + " (\"" + last_command(editor) + "\")");
    check(test, undo_redo_exact(test, before), "undo gives the bytes before, redo the bytes after");
    float position[3] = {0, 0, 0};
    getv(obj(editor.project, L_CLIENT, index), "position", position);
    ray_down({position[0], position[1], position[2]}, origin, direction);
    before = project_bytes(editor);
    SoundDrop replaced = drop_sound(editor, test.renderer, kOtherSound, origin, direction);
    check(test,
          replaced == SOUND_DROP_REPLACED && gets(obj(editor.project, L_CLIENT, index), "sound_name") == kOtherSound &&
              last_command(editor) == "Set sound " + kOtherSound,
          "dropped onto the emitter: its sound replaced (\"" + last_command(editor) + "\")");
    check(test, undo_redo_exact(test, before), "undo gives the bytes before, redo the bytes after");
    undo(editor, test.renderer);  // the emitter plays kSound again
    std::vector<Sel> uses = objects_naming(editor.project, kSound);
    check(test, std::find(uses.begin(), uses.end(), Sel{L_CLIENT, index}) != uses.end(),
          "Find uses of " + kSound + ": " + std::to_string(uses.size()) + " objects, the emitter among them");
    return index;
}

struct Listening {
    XMFLOAT3 offset;
    float yaw;
    const char* where;
};
// Through the editor's own audition path (the frame's update, muted player).
static void test_falloff(MediaTest& test, int emitterIndex) {
    Editor& editor = test.editor;
    float position[3] = {0, 0, 0};
    getv(obj(editor.project, L_CLIENT, emitterIndex), "position", position);
    Audition& audition = editor.sounds.audition;
    audition.spatial = true;
    audition.volume = 0.5f;
    audition.at = {position[0], position[1], position[2]};
    SoundFalloff falloff = read_falloff(editor.vfs, kSound);
    check(test, falloff.preset && falloff.silent > 0,
          "falloff of " + kSound + ": " + two(100 * falloff_gain(falloff, 1)) + " % at 1 m, silent from " +
              two(falloff.silent) + " m, volume factor " + two(falloff.volumeK));
    const Listening places[] = {{{0, 0, -0.5f}, 0, "0.5 m in front"},
                                {{0, 0, -2}, 0, "2 m in front"},
                                {{0, 0, -4}, 0, "4 m in front"},
                                {{-6, 0, 0}, 0, "6 m to the right"},
                                {{6, 0, 0}, 0, "6 m to the left"},
                                {{0, 0, -falloff.silent - 1}, 0, "past silent"},
                                {{0, 0, 3}, XM_PI, "3 m in front, turned around"}};
    float lastGain = 2;
    for (const Listening& place : places) {
        test.renderer.cam.pos = {position[0] + place.offset.x, position[1] + place.offset.y,
                                 position[2] + place.offset.z};
        test.renderer.cam.yaw = place.yaw;
        draw_ui_frames(editor, test.renderer, test.ui, kTestWidth, kTestHeight, 1);
        const AuditionMix& mix = audition.mix;
        float expected = falloff_gain(falloff, mix.distance) * falloff.volumeK;
        bool toRight = place.offset.x < 0;  // the camera stands left of the emitter: it is on the camera's right
        bool toLeft = place.offset.x > 0;
        bool pan = toRight ? mix.pan > 0.9f : toLeft ? mix.pan < -0.9f : fabsf(mix.pan) < 0.01f;
        bool player = fabsf(editor.sounds.player.volume - audition.volume * mix.gain) < 1e-5f &&
                      editor.sounds.player.left == mix.left && editor.sounds.player.right == mix.right;
        bool ahead = place.offset.x == 0 && place.yaw == 0;  // the positions straight ahead, nearest first
        bool farther = !ahead || mix.gain <= lastGain + 1e-6f;
        check(test, fabsf(mix.gain - expected) < 0.01f && pan && player && farther,
              std::string(place.where) + ": " + two(mix.distance) + " m, gain " + two(mix.gain) + ", pan " +
                  two(mix.pan) + " (left " + two(mix.left) + ", right " + two(mix.right) + ")");
        if (ahead)
            lastGain = mix.gain;
    }
    snd_stop(editor.sounds);
    audition.spatial = false;
}

static void write_strip(const std::vector<std::vector<uint8_t>>& pictures, const fs::path& out) {
    UINT width = (UINT)(kPicture * std::max<size_t>(pictures.size(), 1));
    std::vector<uint8_t> strip((size_t)width * kPicture * 4, 0);
    for (size_t picture = 0; picture < pictures.size(); picture++)
        for (int row = 0; row < kPicture; row++)
            memcpy(&strip[((size_t)row * width + picture * kPicture) * 4],
                   &pictures[picture][(size_t)row * kPicture * 4], (size_t)kPicture * 4);
    write_bmp_pixels(out, strip, width, kPicture);
}

int cli_media_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    MediaTest test{editor, renderer, ui};
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    check(test, opened, "open " + args.project);
    if (opened) {
        fs::path data = args.out.parent_path() / "media_test_data";  // its own: the waveforms are made, not read
        std::error_code ignored;
        fs::remove_all(data, ignored);
        editor.settings.workspaces = {Workspace{"offscreen check", editor.settings.game069.u8string(),
                                                editor.settings.game047.u8string(), "", data.u8string()}};
        editor.settings.wsOpen = 0;
        start_offscreen_ui(editor, renderer, ui);
        ui.browser.shown = true;
        frames_until(test, [&] { return editor.assets.stage == IX_DONE; });
        XMFLOAT3 centre = view_point(editor, renderer);
        test_textures(test);
        test_material(test);
        test_sound_list(test);
        int emitter = test_emitters(test, centre);
        if (emitter >= 0)
            test_falloff(test, emitter);
        fs::path picture = args.out;
        picture += ".bmp";
        write_strip(test.pictures, picture);
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}
