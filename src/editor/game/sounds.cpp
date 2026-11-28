// sound_environment: a reverb preset plus an ambient sound inside its box volumes (the linked primitive_geometry
// objects).
// shortcut: no reverb (the sound environments) and no composite layers by distance in the preview; upgrade if
// mixing matters.
#include "game/sounds.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "game/anomalies.h"
#include "project/editor_data.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/sound_emitters.h"
#include "project/selection.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"
#include "ui/ui.h"

bool ends_with(const std::string& text, const char* suffix) {
    size_t length = strlen(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}
void snd_library(const Vfs& vfs, Sounds& sounds) {
    if (!sounds.library.empty())
        return;
    for (auto& [path, entry] : vfs.files) {
        if (path.rfind("sounds/single/", 0) == 0 && ends_with(path, ".raw_options"))
            sounds.library.push_back({path.substr(14, path.size() - 14 - 12), 256});
        else if (path.rfind("sounds/composite/", 0) == 0 && ends_with(path, ".composite_sound"))
            sounds.library.push_back({path.substr(17, path.size() - 17 - 16), 257});
        else if (path.rfind("sounds/collections/", 0) == 0 && ends_with(path, ".sound_collection"))
            sounds.library.push_back({path.substr(19, path.size() - 19 - 17), 258});
    }
    std::sort(sounds.library.begin(), sounds.library.end(),
              [](const SndEntry& left, const SndEntry& right) { return left.name < right.name; });
}
int snd_id(const Vfs& vfs, const std::string& name) {
    if (vfs.exists("sounds/single/" + name + ".raw_options") || vfs.exists("sounds/single/" + name + ".high.ogg"))
        return 256;
    if (vfs.exists("sounds/collections/" + name + ".sound_collection"))
        return 258;
    if (vfs.exists("sounds/composite/" + name + ".composite_sound"))
        return 257;
    return 0;
}
std::string snd_ogg(const Vfs& vfs, const std::string& name, int depth) {
    // A single sound: the best quality that exists.
    for (const char* suffix : {".high.ogg", ".ogg", ".medium.ogg", ".low.ogg"})
        if (vfs.exists("sounds/single/" + name + suffix))
            return "sounds/single/" + name + suffix;
    if (depth > 3)
        return "";

    // A collection or composite: the first enabled item that resolves.
    std::vector<uint8_t> fileBytes;
    for (const char* pattern : {"sounds/collections/%.sound_collection", "sounds/composite/%.composite_sound"}) {
        std::string path = pattern;
        path.replace(path.find('%'), 1, name);
        if (!vfs.read(path, fileBytes))
            continue;
        try {
            bc::Node root = bc::load(fileBytes);
            const bc::Node* items = root.kids.empty() ? nullptr : root.kids[0].child("sound_items");
            if (items)
                for (auto& item : items->kids)
                    if (getf(&item, "enabled", 1) > 0) {
                        std::string found = snd_ogg(vfs, gets(&item, "filename"), depth + 1);
                        if (!found.empty())
                            return found;
                    }
        } catch (...) {
        }
    }
    return "";
}
// 0: unknown, or a sound without a preset that fades with the distance but never ends.
float snd_range(const Vfs& vfs, Sounds& sounds, const std::string& name) {
    auto it = sounds.ranges.find(name);
    if (it != sounds.ranges.end())
        return it->second;
    return sounds.ranges[name] = read_falloff(vfs, name).silent;
}
void snd_stop(Sounds& sounds) {
    player_stop(sounds.player);
    sounds.playing.clear();
}
// False, with a status message, when it cannot play.
bool snd_play(Vfs& vfs, Log& log, Sounds& sounds, const std::string& name, bool loop) {
    snd_stop(sounds);
    if (!kSndCanPlay) {
        log.status = "audition is not built in (built with VOSTOK_VORBIS=OFF)";
        return false;
    }

    std::string ogg = snd_ogg(vfs, name);
    std::vector<uint8_t> oggBytes;
    if (ogg.empty() || !vfs.read(ogg, oggBytes)) {
        report_error(log, "Sound not found: " + name);
        return false;
    }
    int channels = 0, rate = 0;
    short* pcm = nullptr;
    int frames = stb_vorbis_decode_memory(oggBytes.data(), (int)oggBytes.size(), &channels, &rate, &pcm);
    if (frames <= 0 || !pcm) {
        report_error(log, "Cannot decode " + ogg);
        return false;
    }

    std::vector<short> samples(pcm, pcm + (size_t)frames * channels);
    free(pcm);
    if (!player_play(sounds.player, std::move(samples), channels, rate, loop)) {
        report_error(log, "Cannot play " + name + " (no audio device, or more than two channels)");
        return false;
    }
    sounds.playing = name;
    char message[200];
    snprintf(message, sizeof message, "playing %s (%.1f s, %d Hz, %d ch)", name.c_str(),
             frames / (float)std::max(rate, 1), rate, channels);
    log.status = message;
    return true;
}
// Every frame. A sound played once and ended is no longer "playing".
void snd_audition_update(const Vfs& vfs, Sounds& sounds, XMFLOAT3 listener, float yaw) {
    Audition& audition = sounds.audition;
    if (!sounds.playing.empty() && !player_busy(sounds.player))
        sounds.playing.clear();
    if (sounds.playing.empty())
        return;
    if (!audition.spatial) {
        audition.mix = AuditionMix{};
        player_mix(sounds.player, audition.volume, 1, 1);
        return;
    }
    if (audition.falloffFor != sounds.playing) {
        audition.falloff = read_falloff(vfs, sounds.playing);
        audition.falloffFor = sounds.playing;
    }
    audition.mix = audition_mix(audition.falloff, listener, yaw, audition.at);
    player_mix(sounds.player, audition.volume * audition.mix.gain, audition.mix.left, audition.mix.right);
}

XMFLOAT3 view_point(Editor& editor, Renderer& renderer) {
    XMVECTOR cp = XMLoadFloat3(&renderer.cam.pos),
             fwd = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                               cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
    Hit hit = pick(editor, cp, fwd, -1, -1, true);
    XMFLOAT3 point;
    if (hit.inst >= 0)
        point = hit.point;
    else
        XMStoreFloat3(&point, cp + fwd * 10);
    return point;
}
// -1 when there is no object to copy.
int clone_object(Editor& editor, Renderer& renderer, int list, int index, XMFLOAT3 at, float lift) {
    bc::Node* source = obj(editor.project, list, index);
    bc::Node* objects = list_node(editor.project, list);
    if (!source || !objects)
        return -1;
    begin_command(editor.project, "Copy " + gets(source, "name"));
    bc::Node copy = *source;
    fresh_guid(copy);
    strip_editor_fields(copy, true);
    float position[3] = {at.x, at.y + lift, at.z};
    setv(&copy, "position", position);

    // Name it "<base>(N)" with the first N no other object uses.
    std::string base = gets(&copy, "name");
    size_t par = base.rfind('(');
    if (par != std::string::npos && base.back() == ')')
        base = base.substr(0, par);
    for (int number = 1; number < 10000; number++) {
        std::string cand = base + "(" + std::to_string(number) + ")";
        bool used = false;
        for (auto& other : objects->kids)
            if (gets(&other, "name") == cand) {
                used = true;
                break;
            }
        if (used)
            continue;
        if (bc::Node* nameNode = copy.child("name"))
            nameNode->set_text(cand);
        if (bc::Node* fullNameNode = copy.child("full_name")) {
            std::string fullName = fullNameNode->text();
            size_t slash = fullName.rfind('/');
            fullNameNode->set_text((slash == std::string::npos ? "" : fullName.substr(0, slash + 1)) + cand);
        }
        break;
    }

    objects->kids.push_back(copy);
    rebuild(editor, renderer);
    int newIndex = (int)objects->kids.size() - 1;
    select_only(editor, {list, newIndex});
    editor.project.dirty = true;
    return newIndex;
}
int first_of_type(Project& project, const char* type) {
    if (bc::Node* clients = list_node(project, L_CLIENT))
        for (int objectIndex = 0; objectIndex < (int)clients->kids.size(); objectIndex++)
            if (gets(&clients->kids[objectIndex], "game_object_type") == type)
                return objectIndex;
    return -1;
}

void sound_lines(Editor& editor, Renderer& renderer, UiState& ui, FXMVECTOR cp) {
    if (!ui.showSounds || !editor.sounds.showRanges || !editor.project.loaded)
        return;
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (!clients)
        return;

    // A circle at each emitter's range (selected ones always, others only when close to the camera).
    for (auto& instance : editor.project.inst) {
        if (instance.list != L_CLIENT || instance.type != "object_sound")
            continue;
        bool selected = is_selected(editor, L_CLIENT, instance.index);
        if (!selected && XMVectorGetX(XMVector3Length(XMLoadFloat3(&instance.pos) - cp)) > kMarkerDist * 2)
            continue;
        float range = snd_range(editor.vfs, editor.sounds, gets(&clients->kids[instance.index], "sound_name"));
        if (range <= 0)
            continue;
        uint32_t color = rgba(selected ? XMFLOAT3{1, 0.9f, 0.2f} : XMFLOAT3{0.4f, 0.9f, 0.5f}, 0.9f);
        for (int segment = 0; segment < 48; segment++) {
            float angle0 = segment * XM_2PI / 48, angle1 = (segment + 1) * XM_2PI / 48;
            line(renderer,
                 {instance.pos.x + cosf(angle0) * range, instance.pos.y, instance.pos.z + sinf(angle0) * range},
                 {instance.pos.x + cosf(angle1) * range, instance.pos.y, instance.pos.z + sinf(angle1) * range}, color);
        }
    }

    // The selected environment's volumes: each linked geometry's first mesh box (object transform * mesh transform).
    bc::Node* environment = editor.sel.list == L_CLIENT ? obj(editor.project, L_CLIENT, editor.sel.index) : nullptr;
    if (!environment || gets(environment, "game_object_type") != "sound_environment")
        return;
    if (const bc::Node* links = environment->child("primitive_geometries"))
        for (auto& link : links->kids) {
            std::string path = gets(&link, "resolved_path");
            for (auto& volume : clients->kids) {
                if (gets(&volume, "full_name") != path)
                    continue;
                const bc::Node* mesh = volume.get("meshes.0");
                float gp[3] = {0, 0, 0}, gr[3] = {0, 0, 0}, mp[3] = {0, 0, 0}, mr[3] = {0, 0, 0}, ms[3] = {1, 1, 1};
                getv(&volume, "position", gp);
                getv(&volume, "rotation", gr);
                if (mesh) {
                    getv(mesh, "position", mp);
                    getv(mesh, "rotation", mr);
                    getv(mesh, "scale", ms);
                }
                box_lines(renderer,
                          rotation_of(mr) * XMMatrixTranslation(mp[0], mp[1], mp[2]) * rotation_of(gr) *
                              XMMatrixTranslation(gp[0], gp[1], gp[2]),
                          {-ms[0], -ms[1], -ms[2]}, {ms[0], ms[1], ms[2]}, rgba({0.3f, 0.7f, 1}, 0.9f));
                break;
            }
        }
}
void snd_assign(Project& project, Log& log, Sounds& sounds, bc::Node* target, const SndEntry& sound) {
    log.status = "sound set: " + sound.name;
    if (sounds.pickFor == 1) {
        set_emitter_sound(project, *target, sound.name, sound.id);
        return;
    }
    begin_command(project, "Set sound " + sound.name);
    // ambient_sound is an array: [0] the name, [1] the resource_id.
    bc::Node* ambient = target->child("ambient_sound");
    if (ambient && ambient->kids.size() >= 2) {
        ambient->kids[0].set_text(sound.name);
        ambient->kids[1].val = (uint32_t)sound.id;
    }
    project.dirty = true;
}
static void snd_ui_controls(Editor& editor, int emitterCount, int envCount) {
    ImGui::Text("%d emitters, %d environments, %d sounds in the game", emitterCount, envCount,
                (int)editor.sounds.library.size());
    ImGui::Checkbox("show ranges and volumes", &editor.sounds.showRanges);
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        snd_stop(editor.sounds);
    if (!kSndCanPlay)
        ImGui::TextDisabled("Play (>) is off in this build: no Ogg decoder compiled in.");
    if (!editor.sounds.playing.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", editor.sounds.playing.c_str());
    }
}

// Adding an emitter copies the selected or the first one.
static void snd_ui_emitters(Editor& editor, Renderer& renderer, bc::Node* clients, const std::vector<int>& emitters,
                            const std::string& selType) {
    theme::section_header("Emitters");
    if (ImGui::Button("Add emitter at view centre")) {
        int templateIndex =
            selType == "object_sound" ? editor.sel.index : first_of_type(editor.project, "object_sound");
        if (templateIndex < 0)
            editor.log.status = "this map has no sound emitter to copy: copy one from another map (Ctrl+C / Ctrl+V)";
        else if (clone_object(editor, renderer, L_CLIENT, templateIndex, view_point(editor, renderer), 1.5f) >= 0) {
            editor.sounds.pickFor = 1;
            editor.log.status = "emitter added: pick its sound below";
        }
    }
    ImGui::BeginChild("em", {0, 130}, ImGuiChildFlags_Borders);
    for (int emitterIndex : emitters) {
        bc::Node& emitter = clients->kids[emitterIndex];
        std::string soundName = gets(&emitter, "sound_name");
        ImGui::PushID(emitterIndex);
        if (ImGui::SmallButton(">"))
            snd_play(editor.vfs, editor.log, editor.sounds, soundName);
        ImGui::SameLine();
        if (ImGui::Selectable((gets(&emitter, "name") + "   " + soundName).c_str(),
                              is_selected(editor, L_CLIENT, emitterIndex))) {
            select_only(editor, {L_CLIENT, emitterIndex});
            frame_selection(editor, renderer);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

static void snd_ui_emitter_settings(Editor& editor, bc::Node* sel) {
    std::string soundName = gets(sel, "sound_name");
    int id = snd_id(editor.vfs, soundName);
    float range = snd_range(editor.vfs, editor.sounds, soundName);
    ImGui::Text("%s", soundName.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s%s",
                        id == 256   ? "single"
                        : id == 258 ? "collection"
                        : id == 257 ? "composite"
                                    : "NOT IN THE GAME FILES",
                        range > 0 ? ("  range " + std::to_string((int)range) + " m").c_str() : "");
    if (ImGui::Button("Play"))
        snd_play(editor.vfs, editor.log, editor.sounds, soundName);
    ImGui::SameLine();
    if (ImGui::Button(editor.sounds.pickFor == 1 ? "Close picker" : "Change sound..."))
        editor.sounds.pickFor = editor.sounds.pickFor == 1 ? 0 : 1;
    bool changed = false;
    ImGui::PushItemWidth(140);
    for (const char* key : {"is_enabled", "is_important", "fade_in_time", "sound_type"})
        if (bc::Node* field = sel->child(key))
            changed |= edit_node(editor.project, *field, key);
    ImGui::PopItemWidth();
    if (changed)
        editor.project.dirty = true;
}

static void snd_ui_environments(Editor& editor, Renderer& renderer, bc::Node* clients, const std::vector<int>& envs) {
    theme::section_header("Environments (reverb + ambient sound inside box volumes)");
    for (int envIndex : envs) {
        bc::Node& environment = clients->kids[envIndex];
        ImGui::PushID(envIndex);
        const bc::Node* ambient = environment.child("ambient_sound");
        std::string ambientName = ambient && !ambient->kids.empty() ? ambient->kids[0].text() : "";
        if (ImGui::SmallButton(">") && !ambientName.empty())
            snd_play(editor.vfs, editor.log, editor.sounds, ambientName);
        ImGui::SameLine();
        if (ImGui::Selectable((gets(&environment, "name") + "   " + ambientName).c_str(),
                              is_selected(editor, L_CLIENT, envIndex))) {
            select_only(editor, {L_CLIENT, envIndex});
            frame_selection(editor, renderer);
        }
        ImGui::PopID();
    }
}

// True when it changed.
static bool snd_ui_volume(Editor& editor, Renderer& renderer, bc::Node* clients, int volumeIndex) {
    bool changed = false;
    ImGui::PushID(volumeIndex);
    bc::Node* mesh = clients->kids[volumeIndex].get("meshes.0");
    if (ImGui::TreeNode(gets(&clients->kids[volumeIndex], "name").c_str())) {
        bool boxChanged = false;
        float gp[3];
        if (getv(&clients->kids[volumeIndex], "position", gp)) {
            bool moved = ImGui::DragFloat3("position", gp, 0.05f);
            if (ImGui::IsItemActivated())
                begin_command(editor.project, "Move sound volume");
            if (moved) {
                setv(&clients->kids[volumeIndex], "position", gp);
                refresh(editor.project, editor.vfs, renderer, L_CLIENT, volumeIndex);
                boxChanged = true;
            }
        }
        if (mesh)
            for (const char* key : {"position", "rotation", "scale"})
                if (bc::Node* field = mesh->child(key))
                    boxChanged |= edit_node(editor.project, *field, std::string("box ") + key);
        if (boxChanged)
            changed = true;
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}

static void snd_ui_environment_settings(Editor& editor, Renderer& renderer, bc::Node* clients, bc::Node* sel,
                                        const std::set<std::string>& envNames) {
    bool changed = false;
    ImGui::PushItemWidth(200);
    if (bc::Node* envName = sel->child("environment_name")) {
        if (ImGui::BeginCombo("reverb preset", envName->text().c_str())) {
            for (auto& presetName : envNames)
                if (ImGui::Selectable(presetName.c_str(), presetName == envName->text())) {
                    begin_command(editor.project, "Set reverb preset");
                    envName->set_text(presetName);
                    changed = true;
                }
            ImGui::EndCombo();
        }
        changed |= edit_node(editor.project, *envName, "preset name (any the game knows)");
    }
    for (const char* key : {"ambient_sound_fade_out_duration", "force_mono", "is_enabled"})
        if (bc::Node* field = sel->child(key))
            changed |= edit_node(editor.project, *field, key);
    ImGui::PopItemWidth();
    if (ImGui::Button(editor.sounds.pickFor == 2 ? "Close picker" : "Change ambient sound..."))
        editor.sounds.pickFor = editor.sounds.pickFor == 2 ? 0 : 2;
    if (const bc::Node* links = sel->child("primitive_geometries")) {
        ImGui::TextDisabled("%d volumes (blue boxes); click one to move / scale it:", (int)links->kids.size());
        for (auto& link : links->kids) {
            std::string path = gets(&link, "resolved_path");
            for (int volumeIndex = 0; volumeIndex < (int)clients->kids.size(); volumeIndex++)
                if (gets(&clients->kids[volumeIndex], "full_name") == path) {
                    if (snd_ui_volume(editor, renderer, clients, volumeIndex))
                        changed = true;
                    break;
                }
        }
    }
    if (changed)
        editor.project.dirty = true;
}

static void snd_ui_picker(Editor& editor, UiState& ui, bc::Node* sel) {
    theme::section_header(editor.sounds.pickFor == 1 ? "Pick the emitter's sound" : "Pick the ambient sound");
    ImGui::InputTextWithHint("##sf", "filter, e.g. scapes/ or wind", ui.sndFilter, sizeof ui.sndFilter);
    std::string filter = ui.sndFilter;
    std::vector<int> rows;
    for (int soundIndex = 0; soundIndex < (int)editor.sounds.library.size(); soundIndex++)
        if (filter.empty() || editor.sounds.library[soundIndex].name.find(filter) != std::string::npos)
            rows.push_back(soundIndex);
    ImGui::BeginChild("lib", {0, 0}, ImGuiChildFlags_Borders);
    ImGuiListClipper clipper;
    clipper.Begin((int)rows.size());
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            const SndEntry& sound = editor.sounds.library[rows[row]];
            ImGui::PushID(rows[row]);
            if (ImGui::SmallButton(">"))
                snd_play(editor.vfs, editor.log, editor.sounds, sound.name);
            ImGui::SameLine();
            if (ImGui::Selectable((sound.name + (sound.id == 258   ? "   [collection]"
                                                 : sound.id == 257 ? "   [composite]"
                                                                   : ""))
                                      .c_str()))
                snd_assign(editor.project, editor.log, editor.sounds, sel, sound);
            ImGui::PopID();
        }
    ImGui::EndChild();
}

void ui_sounds(Editor& editor, Renderer& renderer, UiState& ui, float top) {
    if (!ui.showSounds)
        return;
    ImGui::SetNextWindowPos({340, top + 30}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(470), theme::px(640)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kSoundsTitle, &ui.showSounds)) {
        ImGui::End();
        return;
    }
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (!clients) {
        ImGui::End();
        return;
    }
    snd_library(editor.vfs, editor.sounds);
    std::vector<int> emitters, envs;
    std::set<std::string> envNames;
    for (int objectIndex = 0; objectIndex < (int)clients->kids.size(); objectIndex++) {
        std::string type = gets(&clients->kids[objectIndex], "game_object_type");
        if (type == "object_sound")
            emitters.push_back(objectIndex);
        else if (type == "sound_environment") {
            envs.push_back(objectIndex);
            envNames.insert(gets(&clients->kids[objectIndex], "environment_name"));
        }
    }
    snd_ui_controls(editor, (int)emitters.size(), (int)envs.size());
    bc::Node* sel = editor.sel.list == L_CLIENT ? obj(editor.project, L_CLIENT, editor.sel.index) : nullptr;
    std::string selType = gets(sel, "game_object_type");
    snd_ui_emitters(editor, renderer, clients, emitters, selType);
    // The selection may have changed above.
    sel = editor.sel.list == L_CLIENT ? obj(editor.project, L_CLIENT, editor.sel.index) : nullptr;
    selType = gets(sel, "game_object_type");
    if (selType == "object_sound")
        snd_ui_emitter_settings(editor, sel);
    snd_ui_environments(editor, renderer, clients, envs);
    if (selType == "sound_environment")
        snd_ui_environment_settings(editor, renderer, clients, sel, envNames);
    if (editor.sounds.pickFor && (selType == (editor.sounds.pickFor == 1 ? "object_sound" : "sound_environment")))
        snd_ui_picker(editor, ui, sel);
    ImGui::End();
}
