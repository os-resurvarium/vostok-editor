// The Import asset window and the small importers (texture, sky, sound); the heavy importers live elsewhere.
#include "tools/asset_import.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "game/sounds.h"
#include "project/edits.h"
#include "project/project.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/probe_bake.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/edit_tools.h"
#include "tools/scene_import.h"
#include "tools/terrain_import.h"
#include "tools/vegetation_import.h"
#include "ui/task_widgets.h"
#include "ui/ui.h"

// Per frame, so the UI keeps drawing during a bake.
static constexpr double kProbeBakeBudgetMs = 12;

static bool asset_browse(HWND owner, std::string& path, const wchar_t* filter) {
    wchar_t buf[1024] = L"";
    OPENFILENAMEW dialog{sizeof dialog};
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = buf;
    dialog.nMaxFile = 1024;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog))
        return false;
    path = fs::path(buf).u8string();
    return true;
}
static bool asset_bytes(const std::string& path, std::vector<uint8_t>& fileBytes) {
    FILE* file = _wfopen(fs::u8path(path).c_str(), L"rb");
    if (!file)
        return false;
    _fseeki64(file, 0, SEEK_END);
    fileBytes.resize((size_t)_ftelli64(file));
    _fseeki64(file, 0, SEEK_SET);
    fileBytes.resize(fread(fileBytes.data(), 1, fileBytes.size(), file));
    fclose(file);
    return true;
}
static std::string asset_stem(const std::string& path) {
    std::string stem = imp_safe(fs::u8path(path).stem().u8string());
    for (auto& character : stem)
        character = (char)tolower((unsigned char)character);
    return stem;
}
static void forget_texture(Renderer& renderer, const std::string& name) {
    for (auto it = renderer.textures.begin(); it != renderer.textures.end();)
        it = it->first.rfind(name + "#", 0) == 0 ? renderer.textures.erase(it) : std::next(it);
}

static bc::Node* env_key(Project& project, const char* key, uint8_t type, bool create = true) {
    bc::Node* environment = env_node(project);
    if (!environment)
        return nullptr;
    bc::Node* field = environment->child(key);
    if (!field && create) {
        environment->kids.push_back(bc::Node{});
        field = &environment->kids.back();
        field->name = key;
        field->hash = bc::name_hash(key);
        field->type = type;
    }
    return field;
}
static void env_text(Project& project, const char* key, const std::string& value) {
    if (bc::Node* field = env_key(project, key, bc::STRING)) {
        field->type = bc::STRING;
        field->set_text(value);
    }
}
static void env_float(Project& project, const char* key, float value, bool create = true) {
    if (bc::Node* field = env_key(project, key, bc::FLOAT, create)) {
        field->data.clear();
        field->set_float(value);
    }
}
static void env_bool(Project& project, const char* key, bool value) {
    if (bc::Node* field = env_key(project, key, bc::BOOL)) {
        field->type = bc::BOOL;
        field->val = value;
        field->data.clear();
    }
}

// The game reads normal maps as DXT5nm: x in alpha, y in green, the other channels 0.
static void to_dxt5nm(Img& im, bool flipGreen) {
    for (size_t pixel = 0; pixel < im.pixels.size(); pixel += 4) {
        uint8_t normalX = im.pixels[pixel + 2], normalY = im.pixels[pixel + 1];
        if (flipGreen)
            normalY = (uint8_t)(255 - normalY);
        im.pixels[pixel] = 0;
        im.pixels[pixel + 1] = normalY;
        im.pixels[pixel + 2] = 0;
        im.pixels[pixel + 3] = normalX;
    }
}

// kind: 0 colour, 1 normal map, 2 grey data.
std::string texture_import(Settings& settings, Vfs& vfs, Renderer& renderer, const std::string& file,
                           const std::string& target, bool replace, int kind, int maxSize, bool flipGreen, bool& ok) {
    ok = false;
    ImpScene none;
    Img im;
    if (!img_load(none, file, im, maxSize))
        return "the image cannot be read (PNG, JPG, TGA, BMP, TIFF)";
    std::string path = "textures/" + target + ".dds";

    // A replacement keeps the original's format (DXT1 stays DXT1 unless it is a normal map).
    if (replace) {
        std::vector<uint8_t> original;
        if (!vfs.read(path, original, false))
            return "the game has no texture " + target;
        bool dxt1 = original.size() > 88 && memcmp(&original[84], "DXT1", 4) == 0;
        bool normal = ends_with(target, "_nmap") || ends_with(target, "_normal") || ends_with(target, "_nm");
        if (normal)
            to_dxt5nm(im, flipGreen);
        else if (im.alpha)
            img_fill_transparent(im);  // cut-outs: no white in the mips
        if (!overlay_write(settings, path, dds_encode(im, !dxt1 || normal)))
            return "cannot write into the overlay folder";
        forget_texture(renderer, target);
        ok = true;
        return "texture " + target + " replaced: " + std::to_string(im.width) + " x " + std::to_string(im.height) +
               (normal ? ", normal map"
                : dxt1 ? ", DXT1"
                       : ", DXT5") +
               "\n  every material that uses it shows the new picture (the game's own options file stays)";
    }

    if (kind == 1)
        to_dxt5nm(im, flipGreen);
    imp_texture(settings, vfs, target, im, kind);
    forget_texture(renderer, target);
    ok = true;
    return "texture " + target + ": " + std::to_string(im.width) + " x " + std::to_string(im.height) +
           "\n  use this name in a material or an environment texture field: " + target;
}

std::string sky_import(Settings& settings, Vfs& vfs, Renderer& renderer, const std::string& file,
                       const std::string& name, bool clouds, bool panorama, bool mirror, bool& ok) {
    ok = false;
    ImpScene none;
    Img im;
    if (!img_load(none, file, im, 4096))
        return "the image cannot be read (PNG, JPG, TGA, BMP, TIFF)";
    int sourceWidth = im.width, sourceHeight = im.height;

    // A full panorama: keep only the sky above the horizon.
    if (panorama) {
        im.height /= 2;
        im.pixels.resize((size_t)im.width * im.height * 4);
    }
    // Seen from inside the dome, the picture is mirrored left to right.
    if (mirror)
        for (int row = 0; row < im.height; row++)
            for (int column = 0; column < im.width / 2; column++)
                for (int channel = 0; channel < 4; channel++)
                    std::swap(im.pixels[((size_t)row * im.width + column) * 4 + channel],
                              im.pixels[((size_t)row * im.width + im.width - 1 - column) * 4 + channel]);
    img_resize(im, 2048, 1024);

    // A quarter turn of the dome matches the game's own skies.
    {
        std::vector<uint8_t> turned(im.pixels.size());
        int shift = im.width - im.width / 4;
        for (int row = 0; row < im.height; row++)
            for (int column = 0; column < im.width; column++)
                memcpy(&turned[((size_t)row * im.width + (column + shift) % im.width) * 4],
                       &im.pixels[((size_t)row * im.width + column) * 4], 4);
        im.pixels.swap(turned);
    }
    memcpy(im.pixels.data(), im.pixels.data() + (size_t)(im.height - 1) * im.width * 4, (size_t)im.width * 4);

    bool ownAlpha = im.alpha;
    for (size_t pixel = 0; pixel < im.pixels.size(); pixel += 4) {
        if (!clouds)
            im.pixels[pixel + 3] = 255;
        else if (!ownAlpha)
            im.pixels[pixel + 3] =
                (uint8_t)((im.pixels[pixel] * 29 + im.pixels[pixel + 1] * 150 + im.pixels[pixel + 2] * 77) >> 8);
    }
    im.alpha = clouds;

    if (!overlay_write(settings, "textures/sky/" + name + ".dds", dds_encode(im, true)))
        return "cannot write into the overlay folder";
    std::vector<uint8_t> options;
    if (vfs.read("textures/sky/sky2.options", options, false))
        overlay_write(settings, "textures/sky/" + name + ".options", options);
    forget_texture(renderer, "sky/" + name);
    ok = true;
    char report[300];
    snprintf(report, sizeof report, "%s sky/%s: 2048 x 1024 from a %d x %d %s%s",
             clouds ? "cloud layer" : "sky picture", name.c_str(), sourceWidth, sourceHeight,
             panorama ? "panorama (upper half used)" : "dome picture",
             clouds ? (ownAlpha ? ", cover from the picture's alpha" : ", cover from its brightness") : "");
    return report;
}

void sky_apply(Project& project, Log& log, const std::string& name, bool clouds, float strength, float rotation,
               bool replaceSky, bool hideClouds) {
    if (!project.loaded || !env_node(project)) {
        log.status = "open a map to use the sky";
        return;
    }
    begin_command(project, clouds ? "Set cloud layer" : "Set sky");
    if (clouds) {
        env_bool(project, "use_sky_clouds", true);
        env_text(project, "sky_clouds_texture", "sky/" + name);
        env_float(project, "clouds_opacity", strength);
        env_float(project, "sky_clouds_rotation", rotation, false);
        env_float(project, "clouds_rounds_per_minute", 0, false);
    } else {
        env_bool(project, "use_stratosphere", true);
        env_text(project, "stratosphere_texture", "sky/" + name);
        env_float(project, "stratosphere_opacity", strength);
        env_float(project, "stratosphere_rotation", rotation, false);
        env_float(project, "stratosphere_rounds_per_minute", 0, false);
        if (replaceSky)
            env_float(project, "sky_intensity", 0);
        if (hideClouds)
            env_bool(project, "use_sky_clouds", false);
    }
    project.dirty = true;
    log.status =
        std::string(clouds ? "cloud layer " : "sky ") + name + " set on " + project.name + " (save to keep it)";
}

std::string sound_import(const Settings& settings, const Vfs& vfs, Sounds& sounds, const std::string& file,
                         const std::string& name, float volume, bool& ok) {
    // The game plays only Ogg Vorbis.
    ok = false;
    std::vector<uint8_t> ogg;
    if (!asset_bytes(file, ogg))
        return "the file cannot be read";
    if (ogg.size() < 64 || memcmp(ogg.data(), "OggS", 4) != 0)
        return "not an Ogg file: the game plays Ogg Vorbis (Audacity: File > Export > Export as OGG)";
    if (!kSndCanPlay)
        return "this build has no Ogg Vorbis decoder, so the sound cannot be checked";
    int channels = 0, rate = 0;
    short* pcm = nullptr;
    int frames = stb_vorbis_decode_memory(ogg.data(), (int)ogg.size(), &channels, &rate, &pcm);
    if (frames <= 0 || channels <= 0 || rate <= 0) {
        free(pcm);
        return "not an Ogg Vorbis sound (an Opus or FLAC file inside Ogg is not played by the game)";
    }

    // The game wants an .rms file next to the sound: step (0.02 s), length in ms, window count, then the RMS
    // loudness of each 20 ms window.
    uint32_t durationMs = (uint32_t)(frames * 1000.0 / rate), windows = (durationMs + 19) / 20,
             window = std::max(1, rate / 50);
    std::vector<uint8_t> rms(12 + windows * 4);
    float step = 0.02f;
    memcpy(&rms[0], &step, 4);
    memcpy(&rms[4], &durationMs, 4);
    memcpy(&rms[8], &windows, 4);
    for (uint32_t windowIndex = 0; windowIndex < windows; windowIndex++) {
        long long from = (long long)windowIndex * window, to = std::min<long long>(frames, from + window);
        double sum = 0;
        for (long long frame = from; frame < to; frame++)
            for (int channel = 0; channel < channels; channel++) {
                double sample = pcm[frame * channels + channel] / 32768.0;
                sum += sample * sample;
            }
        float value = to > from ? (float)sqrt(sum / ((to - from) * channels)) : 0.f;
        memcpy(&rms[12 + windowIndex * 4], &value, 4);
    }
    free(pcm);

    // The options file is copied from a game sound so every field keeps its type.
    std::vector<uint8_t> fileBytes;
    std::string tmpl = "sounds/single/ambient/campfire/campfire.raw_options";
    if (!vfs.exists(tmpl))
        for (auto& [path, entry] : vfs.files)
            if (path.rfind("sounds/single/", 0) == 0 && ends_with(path, ".raw_options")) {
                tmpl = path;
                break;
            }
    if (!vfs.read(tmpl, fileBytes, false))
        return "the game has no sound options to start from";
    bc::Node options = bc::load(fileBytes);
    if (bc::Node* volumeNode = options.get("options.volume_k"))
        volumeNode->set_float(volume);
    if (vfs.exists("sounds/spl/default.spl"))
        if (bc::Node* presetNode = options.get("options.spl_preset"))
            presetNode->set_text("default");

    std::string base = "sounds/single/" + name;
    if (!overlay_write(settings, base + ".high.ogg", ogg) || !overlay_write(settings, base + ".high.rms", rms) ||
        !overlay_write(settings, base + ".raw_options", bc::dump(options)))
        return "cannot write into the overlay folder";
    snd_library(vfs, sounds);
    auto same_name = [&](const SndEntry& entry) {
        return entry.name == name;
    };
    if (std::none_of(sounds.library.begin(), sounds.library.end(), same_name)) {
        sounds.library.push_back({name, 256});
        auto by_name = [](const SndEntry& first, const SndEntry& second) {
            return first.name < second.name;
        };
        std::sort(sounds.library.begin(), sounds.library.end(), by_name);
    }
    ok = true;
    char report[300];
    snprintf(report, sizeof report, "sound %s: %.2f s, %d channel%s, %d Hz\n  it is in the Sounds panel's library now",
             name.c_str(), durationMs / 1000.0, channels, channels == 1 ? "" : "s", rate);
    return std::string(report) + (rate != 44100 ? "\n  note: the game's own sounds are 44100 Hz" : "");
}

void sound_place(Editor& editor, Renderer& renderer, const std::string& name, bool ambient) {
    if (!editor.project.loaded) {
        editor.log.status = "open a map first";
        return;
    }
    if (ambient) {
        int environment = first_of_type(editor.project, "sound_environment");
        if (environment < 0) {
            editor.log.status = "this map has no sound environment";
            return;
        }
        editor.sounds.pickFor = 2;
        snd_assign(editor.project, editor.log, editor.sounds, obj(editor.project, L_CLIENT, environment), {name, 256});
        return;
    }
    int src = first_of_type(editor.project, "object_sound");
    if (src < 0) {
        editor.log.status = "this map has no sound emitter to copy";
        return;
    }
    CommandGroup group(editor.project, "Add sound emitter " + name);
    int emitter = clone_object(editor, renderer, L_CLIENT, src, view_point(editor, renderer), 1.5f);
    if (emitter < 0)
        return;
    editor.sounds.pickFor = 1;
    snd_assign(editor.project, editor.log, editor.sounds, obj(editor.project, L_CLIENT, emitter), {name, 256});
    editor.log.status = "emitter for " + name + " placed at the view centre";
}

// Disabled until a file and a name are given; its tooltip says which one is missing.
static bool import_button(const char* label, const std::string& file, const std::string& name) {
    bool missing = file.empty() || name.empty();
    ImGui::BeginDisabled(missing);
    bool pressed = ImGui::Button(label);
    ImGui::EndDisabled();
    if (missing)
        ImGui::SetItemTooltip("%s", file.empty() ? "Choose a file first" : "Give it a name first");
    return pressed && !missing;
}

static void ui_import_model(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("OBJ (+MTL), glTF / GLB and binary FBX with their textures become a game model with materials, "
                       "DXT textures and collision. It then appears in the asset browser.");
    ImGui::InputText("file##model", &ui.impFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##model") &&
        asset_browse(renderer.window, ui.impFile,
                     L"3D models (*.obj;*.gltf;*.glb;*.fbx)\0*.obj;*.gltf;*.glb;*.fbx\0All files\0*.*\0"))
        ui.impName = "import/" + asset_stem(ui.impFile);
    ImGui::InputText("model name", &ui.impName);
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::InputFloat("scale", &ui.impOpt.scale, 0, 0, "%.4f");
    ImGui::SameLine();
    if (ImGui::SmallButton("1"))
        ui.impOpt.scale = 1;
    ImGui::SameLine();
    if (ImGui::SmallButton("cm -> m"))
        ui.impOpt.scale = 0.01f;
    ImGui::SameLine();
    if (ImGui::SmallButton("inch -> m"))
        ui.impOpt.scale = 0.0254f;
    ImGui::SameLine();
    ImGui::TextDisabled("(FBX units are applied already)");
    ImGui::Checkbox("z is up in the file", &ui.impOpt.zUp);
    ImGui::SameLine();
    ImGui::Checkbox("flip faces", &ui.impOpt.flipWinding);
    ImGui::SameLine();
    ImGui::Checkbox("flip normal map green", &ui.impOpt.flipGreen);
    ImGui::Checkbox("collision from the mesh", &ui.impOpt.collision);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(170));
    if (ImGui::BeginCombo("surface type", kImpGameMats[ui.impMat].name)) {
        for (int material = 0; material < (int)(sizeof kImpGameMats / sizeof *kImpGameMats); material++)
            if (ImGui::Selectable(kImpGameMats[material].name, material == ui.impMat))
                ui.impMat = material;
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::InputInt("largest texture", &ui.impOpt.maxTexture, 0);
    ui.impOpt.maxTexture = std::clamp(ui.impOpt.maxTexture, 64, 4096);
    if (import_button("Import##model", ui.impFile, ui.impName)) {
        ui.impOpt.gameMaterial = kImpGameMats[ui.impMat].name;
        ui.impOpt.gameMaterialId = kImpGameMats[ui.impMat].id;
        bool ok = false;
        ui.impReport = imp_run(editor, renderer, fs::u8path(ui.impFile), ui.impName, ui.impOpt, ok);
        logln(editor.log, "> import model " + ui.impFile + "\n" + ui.impReport);
        if (ok) {
            ui.impLast = ui.impName;
            index_restart(editor.assets);
            editor.log.status = "imported " + ui.impName;
        } else
            report_error(editor.log, "Model import failed: the Import asset window says why");
    }
    if (!ui.impLast.empty() && editor.project.loaded) {
        ImGui::SameLine();
        if (ImGui::Button("Place it at the view centre")) {
            XMFLOAT3 centre = view_point(editor, renderer);
            float position[3] = {centre.x, centre.y, centre.z};
            int placed = place_model(editor, renderer, ui.impLast, position, ui.impOpt.collision);
            if (placed >= 0)
                select_only(editor, {L_VISUAL, placed});
        }
    }
}

static void ui_import_texture(Settings& settings, Vfs& vfs, Log& log, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("A picture becomes a game texture (DXT with mips). Import it as a new texture for materials and "
                       "environment fields, or replace one of the game's textures: every model that uses it changes.");
    ImGui::InputText("picture##tex", &ui.texFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##tex") &&
        asset_browse(
            renderer.window, ui.texFile,
            L"Pictures (*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.tif;*.tiff\0All "
            L"files\0*.*\0") &&
        !ui.texReplace)
        ui.texName = "import/" + asset_stem(ui.texFile);
    if (ImGui::RadioButton("new texture", !ui.texReplace))
        ui.texReplace = false;
    ImGui::SameLine();
    if (ImGui::RadioButton("replace a game texture", ui.texReplace))
        ui.texReplace = true;
    if (!ui.texReplace) {
        ImGui::InputText("texture name", &ui.texName);
        const char* kinds[] = {"colour (albedo)", "normal map", "grey data (smoothness, metalness, masks)"};
        ImGui::SetNextItemWidth(theme::px(260));
        ImGui::Combo("kind", &ui.texKind, kinds, 3);
    } else {
        if (ui.texList.empty()) {
            for (auto& [path, entry] : vfs.files)
                if (path.rfind("textures/", 0) == 0 && ends_with(path, ".dds"))
                    ui.texList.push_back(path.substr(9, path.size() - 13));
            std::sort(ui.texList.begin(), ui.texList.end());
        }
        ImGui::InputText("filter##tex", &ui.texFilter);
        ImGui::SameLine();
        ImGui::TextDisabled("%d textures", (int)ui.texList.size());
        if (ImGui::BeginListBox("##texlist", ImVec2(-1, 150))) {
            int shown = 0;
            for (auto& texture : ui.texList) {
                if (!ui.texFilter.empty() && texture.find(ui.texFilter) == std::string::npos)
                    continue;
                if (++shown > 300) {
                    ImGui::TextDisabled("... type more of the name");
                    break;
                }
                if (ImGui::Selectable(texture.c_str(), ui.texName == texture))
                    ui.texName = texture;
            }
            ImGui::EndListBox();
        }
        ImGui::Text("replaces: %s", ui.texName.c_str());
    }
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::InputInt("largest size", &ui.texMax, 0);
    ui.texMax = std::clamp(ui.texMax, 64, 4096);
    ImGui::SameLine();
    ImGui::Checkbox("flip normal map green##tex", &ui.texFlip);
    if (import_button("Import##tex", ui.texFile, ui.texName)) {
        bool ok = false;
        ui.impReport = texture_import(settings, vfs, renderer, ui.texFile, ui.texName, ui.texReplace, ui.texKind,
                                      ui.texMax, ui.texFlip, ok);
        logln(log, "> import texture " + ui.texFile + "\n" + ui.impReport);
        if (ok)
            log.status = "texture " + ui.texName + " written";
        else
            report_error(log, "Texture import failed: the Import asset window says why");
    }
}

static void ui_import_sky(Editor& editor, Renderer& renderer, UiState& ui, bool clouds) {
    int slot = clouds ? 1 : 0;
    if (clouds)
        ImGui::TextWrapped("A picture becomes the map's cloud layer. The game lights it with the sun; its alpha (or, "
                           "without alpha, its brightness) is how much cloud covers each part of the sky.");
    else
        ImGui::TextWrapped("A panorama becomes the map's sky. A full 360 x 180 panorama (2:1, equirectangular) is used "
                           "from the horizon up; the computed sky behind it can be switched off so only the picture "
                           "shows. Look at it in View > Game view.");
    ImGui::InputText(clouds ? "picture##clouds" : "panorama##sky", &ui.skyFile[slot]);
    ImGui::SameLine();
    if (ImGui::Button(clouds ? "Browse...##clouds" : "Browse...##sky") &&
        asset_browse(
            renderer.window, ui.skyFile[slot],
            L"Pictures (*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.tif;*.tiff\0All "
            L"files\0*.*\0"))
        ui.skyName[slot] = (clouds ? "clouds_" : "sky_") + asset_stem(ui.skyFile[slot]);
    ImGui::InputText(clouds ? "name##clouds" : "name##sky", &ui.skyName[slot]);
    ImGui::Checkbox(clouds ? "full panorama (use the upper half)##clouds" : "full panorama (use the upper half)##sky",
                    &ui.skyPanorama[slot]);
    ImGui::SameLine();
    ImGui::Checkbox(clouds ? "seen from inside (mirror)##clouds" : "seen from inside (mirror)##sky",
                    &ui.skyMirror[slot]);
    ImGui::SetNextItemWidth(theme::px(160));
    ImGui::SliderFloat(clouds ? "cover##clouds" : "brightness##sky", &ui.skyStrength[slot], 0.f, clouds ? 1.f : 4.f,
                       "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(160));
    ImGui::SliderFloat(clouds ? "turn##clouds" : "turn##sky", &ui.skyRotation[slot], 0.f, 360.f, "%.0f deg");
    if (!clouds) {
        ImGui::Checkbox("switch the computed sky off", &ui.skyReplace);
        ImGui::SameLine();
        ImGui::Checkbox("hide the cloud layer", &ui.skyHideClouds);
    }
    if (import_button(clouds ? "Import and use on this map##clouds" : "Import and use on this map##sky",
                      ui.skyFile[slot], ui.skyName[slot])) {
        bool ok = false;
        ui.impReport = sky_import(editor.settings, editor.vfs, renderer, ui.skyFile[slot], ui.skyName[slot], clouds,
                                  ui.skyPanorama[slot], ui.skyMirror[slot], ok);
        logln(editor.log,
              "> import " + std::string(clouds ? "clouds " : "sky ") + ui.skyFile[slot] + "\n" + ui.impReport);
        if (ok) {
            ui.assetLast[slot] = ui.skyName[slot];
            sky_apply(editor.project, editor.log, ui.skyName[slot], clouds, ui.skyStrength[slot], ui.skyRotation[slot],
                      ui.skyReplace, ui.skyHideClouds);
        } else
            report_error(editor.log, std::string(clouds ? "Clouds" : "Sky") +
                                         " import failed: the Import asset window says why");
    }
    if (!ui.assetLast[slot].empty()) {
        ImGui::SameLine();
        if (ImGui::Button(clouds ? "Apply the settings again##clouds" : "Apply the settings again##sky"))
            sky_apply(editor.project, editor.log, ui.assetLast[slot], clouds, ui.skyStrength[slot],
                      ui.skyRotation[slot], ui.skyReplace, ui.skyHideClouds);
    }
}

static void ui_import_sound(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("An Ogg Vorbis file becomes a game sound (the game plays only Ogg Vorbis: export WAV or MP3 to "
                       "OGG first, for example with Audacity). It joins the Sounds panel's library; place it as an "
                       "emitter or make it the map's ambience.");
    ImGui::InputText("file##snd", &ui.sndFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##snd") &&
        asset_browse(renderer.window, ui.sndFile, L"Ogg Vorbis (*.ogg)\0*.ogg\0All files\0*.*\0"))
        ui.sndName = "custom/" + asset_stem(ui.sndFile);
    ImGui::InputText("sound name", &ui.sndName);
    ImGui::SetNextItemWidth(theme::px(160));
    ImGui::SliderFloat("volume", &ui.sndVolume, 0.f, 2.f, "%.2f");
    if (import_button("Import##snd", ui.sndFile, ui.sndName)) {
        bool ok = false;
        ui.impReport =
            sound_import(editor.settings, editor.vfs, editor.sounds, ui.sndFile, ui.sndName, ui.sndVolume, ok);
        logln(editor.log, "> import sound " + ui.sndFile + "\n" + ui.impReport);
        if (ok)
            ui.assetLast[2] = ui.sndName;
        if (ok)
            editor.log.status = "sound " + ui.sndName + " imported";
        else
            report_error(editor.log, "Sound import failed: the Import asset window says why");
    }
    if (!ui.assetLast[2].empty() && editor.project.loaded) {
        ImGui::SameLine();
        if (ImGui::Button("Place an emitter at the view centre"))
            sound_place(editor, renderer, ui.assetLast[2], false);
        ImGui::SameLine();
        if (ImGui::Button("Use as the map's ambience"))
            sound_place(editor, renderer, ui.assetLast[2], true);
        if (kSndCanPlay) {
            ImGui::SameLine();
            if (ImGui::Button("Play##snd"))
                snd_play(editor.vfs, editor.log, editor.sounds, ui.assetLast[2]);
        }
    }
}

static void ui_import_scene(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("A whole scene (glTF 2.0, as Unreal's glTF exporter or Unity's glTFast / UnityGLTF write it) "
                       "goes into the open map: "
                       "every source mesh becomes one game model (materials and textures written once), every object "
                       "in the scene a placed "
                       "mesh with its position, rotation and scale. Ground, vegetation and lighting have their own "
                       "steps (see docs/formats.md).");
    ImGui::InputText("scene file", &ui.sceneFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##scene") &&
        asset_browse(renderer.window, ui.sceneFile, L"glTF scenes (*.gltf;*.glb)\0*.gltf;*.glb\0All files\0*.*\0"))
        ui.sceneName = "import/" + asset_stem(ui.sceneFile);
    ImGui::InputText("models under", &ui.sceneName);
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::InputFloat("scale##scene", &ui.sceneOpt.imp.scale, 0, 0, "%.4f");
    ImGui::SameLine();
    ImGui::TextDisabled("1 = metres (glTF), 0.01 = centimetres");
    ImGui::Checkbox("z is up in the file##scene", &ui.sceneOpt.imp.zUp);
    ImGui::SameLine();
    ImGui::Checkbox("collision from the meshes##scene", &ui.sceneOpt.imp.collision);
    ImGui::SetNextItemWidth(theme::px(170));
    if (ImGui::BeginCombo("surface type##scene", kImpGameMats[ui.sceneMat].name)) {
        for (int material = 0; material < (int)(sizeof kImpGameMats / sizeof *kImpGameMats); material++)
            if (ImGui::Selectable(kImpGameMats[material].name, material == ui.sceneMat))
                ui.sceneMat = material;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::InputInt("largest texture##scene", &ui.sceneOpt.imp.maxTexture, 0);
    ui.sceneOpt.imp.maxTexture = std::clamp(ui.sceneOpt.imp.maxTexture, 64, 4096);
    ImGui::SetNextItemWidth(theme::px(300));
    ImGui::InputFloat3("the scene's origin goes to", ui.sceneOpt.offset);
    ImGui::SameLine();
    if (ImGui::Button("view centre##scene") && editor.project.loaded) {
        XMFLOAT3 centre = view_point(editor, renderer);
        ui.sceneOpt.offset[0] = centre.x;
        ui.sceneOpt.offset[1] = centre.y;
        ui.sceneOpt.offset[2] = centre.z;
    }
    if (import_button("Import into this map##scene", ui.sceneFile, ui.sceneName)) {
        ui.sceneOpt.imp.gameMaterial = kImpGameMats[ui.sceneMat].name;
        ui.sceneOpt.imp.gameMaterialId = kImpGameMats[ui.sceneMat].id;
        bool ok = false;
        ui.impReport = scene_import(editor, renderer, fs::u8path(ui.sceneFile), ui.sceneName, ui.sceneOpt, true, ok);
        logln(editor.log, "> import scene " + ui.sceneFile + "\n" + ui.impReport);
        if (!ok)
            report_error(editor.log, "Scene import failed: the Import asset window says why");
    }
}

static void ui_import_terrain(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("Ground from a heightmap: a terrain description (JSON: heightmap, size and height range in "
                       "metres, ground layers "
                       "with texture, normal map, tiling and weight map; see docs/formats.md) becomes tiled ground models "
                       "with collision, the "
                       "layers baked into each tile's textures. Same frame and origin as the scene import, so ground "
                       "and buildings line up.");
    ImGui::InputText("terrain description", &ui.terrFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##terrain"))
        asset_browse(renderer.window, ui.terrFile, L"Terrain description (*.json)\0*.json\0All files\0*.*\0");
    ImGui::InputText("models under##terrain", &ui.terrName);
    ImGui::SetNextItemWidth(theme::px(300));
    ImGui::InputFloat3("the origin goes to##terrain", ui.terrOpt.offset);
    ImGui::SameLine();
    if (ImGui::Button("same as the scene##terrain"))
        memcpy(ui.terrOpt.offset, ui.sceneOpt.offset, sizeof ui.terrOpt.offset);
    if (import_button("Import into this map##terrain", ui.terrFile, ui.terrName)) {
        bool ok = false;
        ui.impReport = terrain_import(editor, renderer, fs::u8path(ui.terrFile), ui.terrName, ui.terrOpt, ok);
        logln(editor.log, "> import terrain " + ui.terrFile + "\n" + ui.impReport);
        if (!ok)
            report_error(editor.log, "Terrain import failed: the Import asset window says why");
    }
}

static void ui_import_vegetation(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("Plants: a vegetation description (JSON: each plant a model file, a collision rule and its "
                       "positions; see docs/formats.md). "
                       "Trees are placed one by one and collide only with their trunks; plants marked \"batch\" "
                       "(grass, flowers) are merged "
                       "per 64 m cell without collision. Same frame and origin as the scene import.");
    ImGui::InputText("vegetation description", &ui.vegFile);
    ImGui::SameLine();
    if (ImGui::Button("Browse...##veg"))
        asset_browse(renderer.window, ui.vegFile, L"Vegetation description (*.json)\0*.json\0All files\0*.*\0");
    ImGui::InputText("models under##veg", &ui.vegName);
    ImGui::SetNextItemWidth(theme::px(300));
    ImGui::InputFloat3("the origin goes to##veg", ui.vegOpt.offset);
    ImGui::SameLine();
    if (ImGui::Button("same as the scene##veg"))
        memcpy(ui.vegOpt.offset, ui.sceneOpt.offset, sizeof ui.vegOpt.offset);
    if (import_button("Import into this map##veg", ui.vegFile, ui.vegName)) {
        bool ok = false;
        ui.impReport = vegetation_import(editor, renderer, fs::u8path(ui.vegFile), ui.vegName, ui.vegOpt, ok);
        logln(editor.log, "> import vegetation " + ui.vegFile + "\n" + ui.impReport);
        if (!ok)
            report_error(editor.log, "Vegetation import failed: the Import asset window says why");
    }
}

static void ui_bake_lighting(Editor& editor, Renderer& renderer, UiState& ui) {
    ImGui::TextWrapped("Lighting for imported geometry: the game cannot capture its light probes, so new ground and "
                       "buildings have none. "
                       "This places box probes over everything imported (one per floor along each cell: rooms get "
                       "their own), renders the "
                       "light arriving at each from the sun and sky, twice (the second time with the first bake as "
                       "bounce light), and stores "
                       "them as the game's own probes. Again after moving geometry. Takes a while on big maps.");
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::SliderFloat("cell size##bake", &ui.bakeCell, 6, 64, "%.0f m");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::SliderFloat("capture EV##bake", &ui.bakeEv, 8, 16, "%.0f");
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::SliderFloat("sun share in ambient##bake", &renderer.probeBake.sunShare, 0, 0.5f, "%.2f");
    ImGui::SameLine();
    ImGui::TextDisabled("0.12 = like the shipped probes");
    const int sizes[] = {64, 128, 256};
    ImGui::SetNextItemWidth(theme::px(120));
    if (ImGui::BeginCombo("cube size##bake", std::to_string(ui.bakeRes).c_str())) {
        for (int size : sizes)
            if (ImGui::Selectable(std::to_string(size).c_str(), size == ui.bakeRes))
                ui.bakeRes = size;
        ImGui::EndCombo();
    }
    if (ImGui::Button("Bake lighting##bake") && editor.project.loaded) {
        std::string problem = probe_bake_start(editor, renderer, ui.bakeCell, ui.bakeRes, ui.bakeEv, nullptr, nullptr);
        ui.impReport = problem.empty() ? "baking lighting ..." : problem;
    }
}

// Called every frame; the modal window keeps the map unchanged while it bakes.
void ui_probe_bake_run(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!renderer.probeBake.run)
        return;
    std::string report;
    if (probe_bake_step(editor, renderer, ui, deadline_in(kProbeBakeBudgetMs), report)) {
        ui.impReport = report;
        logln(editor.log, "> bake lighting\n" + report);
        return;
    }
    const char* title = "Baking lighting###probebake";
    if (!ImGui::IsPopupOpen(title))
        ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    std::optional<Task> task = task_latest(editor.tasks, "probes");
    if (task)
        ui_task_bar(*task, ImGui::GetFontSize() * 28, !editor.settings.headless);
    ImGui::TextDisabled("The map is locked while the probes are captured.");
    if (ImGui::Button("Cancel")) {
        probe_bake_cancel(editor, renderer);
        ui.impReport = "lighting bake cancelled: the map is as it was";
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ui.assetTab >= 10 selects tab ui.assetTab - 10 once.
void ui_import(Editor& editor, Renderer& renderer, UiState& ui, float screenWidth, float top) {
    if (!ui.showImport2)
        return;
    ImGui::SetNextWindowPos({screenWidth / 2 - 300, top + 60}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(620), theme::px(560)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kImportTitle, &ui.showImport2)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##assettabs")) {
        const char* names[] = {"Model", "Texture", "Skybox",     "Clouds",  "Sound",
                               "Scene", "Terrain", "Vegetation", "Lighting"};
        for (int tab = 0; tab < 9; tab++) {
            if (!ImGui::BeginTabItem(names[tab], nullptr, ui.assetTab == tab + 10 ? ImGuiTabItemFlags_SetSelected : 0))
                continue;
            if (tab == 0)
                ui_import_model(editor, renderer, ui);
            else if (tab == 1)
                ui_import_texture(editor.settings, editor.vfs, editor.log, renderer, ui);
            else if (tab == 4)
                ui_import_sound(editor, renderer, ui);
            else if (tab == 5)
                ui_import_scene(editor, renderer, ui);
            else if (tab == 6)
                ui_import_terrain(editor, renderer, ui);
            else if (tab == 7)
                ui_import_vegetation(editor, renderer, ui);
            else if (tab == 8)
                ui_bake_lighting(editor, renderer, ui);
            else
                ui_import_sky(editor, renderer, ui, tab == 3);
            ImGui::EndTabItem();
        }
        if (ui.assetTab >= 10)
            ui.assetTab = 0;
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    ImGui::TextWrapped("%s", ui.impReport.c_str());
    ImGui::End();
}
