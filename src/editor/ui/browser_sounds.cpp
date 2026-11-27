#include "ui/browser_sounds.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/sounds.h"
#include "project/project.h"
#include "project/sound_emitters.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "ui/ui.h"

// A share of its width.
static const float kWaveHeight = 0.35f;

// Scaled so the loudest sample fills the height: quiet ambient sounds stay readable.
void draw_waveform(ImDrawList* drawList, const std::vector<WavePeak>& peaks, ImVec2 low, ImVec2 high, ImU32 colour) {
    int loudest = 1;
    for (const WavePeak& peak : peaks)
        loudest = std::max({loudest, -(int)peak.low, (int)peak.high});
    float middle = (low.y + high.y) / 2;
    float half = (high.y - low.y) / 2 * 127.f / loudest;
    float columnWidth = (high.x - low.x) / std::max<size_t>(peaks.size(), 1);
    drawList->AddLine({low.x, middle}, {high.x, middle}, (colour & 0x00FFFFFF) | 0x40000000);
    for (size_t column = 0; column < peaks.size(); column++) {
        float x = low.x + (column + 0.5f) * columnWidth;
        float top = middle - peaks[column].high / 127.f * half;
        float bottom = middle - peaks[column].low / 127.f * half;
        drawList->AddLine({x, top}, {x, std::max(bottom, top + 1)}, colour, std::max(1.f, columnWidth));
    }
}
// Made within the frame's budget; a faint line until then.
void sound_strip(Editor& editor, const Asset& asset, ImVec2 low, ImVec2 high) {
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    if (const std::vector<WavePeak>* peaks = wave_find(editor.waves, editor.vfs, asset))
        draw_waveform(drawList, *peaks, low, high, theme::col(theme::KIND_SOUNDS, 0.8f));
    else
        drawList->AddLine({low.x, (low.y + high.y) / 2}, {high.x, (low.y + high.y) / 2},
                          theme::col(theme::KIND_SOUNDS, 0.25f));
}

// The selected emitter when it plays the sound, else the point the view centre looks at.
static std::string place_audition(Editor& editor, Renderer& renderer, const Asset& asset) {
    Audition& audition = editor.sounds.audition;
    const bc::Node* selected = editor.sel.list == L_CLIENT ? obj(editor.project, L_CLIENT, editor.sel.index) : nullptr;
    float position[3] = {0, 0, 0};
    if (selected && gets(selected, "game_object_type") == "object_sound" && getv(selected, "position", position)) {
        audition.at = {position[0], position[1], position[2]};
        return "the selected emitter " + gets(selected, "name") +
               (gets(selected, "sound_name") == asset.name ? "" : " (it plays another sound)");
    }
    audition.at = editor.project.loaded ? view_point(editor, renderer) : renderer.cam.pos;
    return "the point the view centre looks at";
}
void sound_activate(Editor& editor, Renderer&, const Asset& asset) {
    snd_play(editor.vfs, editor.log, editor.sounds, asset.name, editor.sounds.audition.loop);
}

static void preview_waveform(Editor& editor, const Asset& asset, float side) {
    ImVec2 low = ImGui::GetCursorScreenPos();
    ImVec2 high{low.x + side, low.y + side * kWaveHeight};
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(low, high, theme::col(theme::BG_WELL), 3);
    if (const std::vector<WavePeak>* peaks = wave_find(editor.waves, editor.vfs, asset))
        draw_waveform(drawList, *peaks, low, high, theme::col(theme::KIND_SOUNDS));
    else
        drawList->AddText({low.x + 4, low.y + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), "decoding ...");
    bool playing = editor.sounds.playing == asset.name;
    double seconds = playing ? player_seconds(editor.sounds.player) : 0;
    float along = asset.seconds > 0 ? (float)std::clamp(seconds / asset.seconds, 0.0, 1.0) : 0;
    if (playing)
        drawList->AddLine({low.x + along * side, low.y}, {low.x + along * side, high.y}, theme::col(theme::ACCENT), 2);
    char text[64];
    snprintf(text, sizeof text, "%.2f / %.2f s", seconds, asset.seconds);
    drawList->AddText({low.x + 4, high.y - ImGui::GetTextLineHeight() - 1}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                      text);
    ImGui::Dummy({side, side * kWaveHeight});
}
static void playback_controls(Editor& editor, Renderer& renderer, const Asset& asset) {
    Audition& audition = editor.sounds.audition;
    if (ImGui::Button("Play"))
        sound_activate(editor, renderer, asset);
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        snd_stop(editor.sounds);
    ImGui::SameLine();
    theme::toggle("loop", &audition.loop);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##volume", &audition.volume, 0, 1, "volume %.2f");
    if (!kSndCanPlay)
        ImGui::TextDisabled("Playing is off in this build: no Ogg decoder compiled in.");
}
static void audition_controls(Editor& editor, Renderer& renderer, SoundPane& pane, const Asset& asset) {
    Audition& audition = editor.sounds.audition;
    if (theme::toggle("3D from the camera", &audition.spatial) && audition.spatial)
        pane.auditionAt = place_audition(editor, renderer, asset);
    if (!audition.spatial)
        return;
    ImGui::SameLine();
    if (ImGui::SmallButton("Move here"))
        pane.auditionAt = place_audition(editor, renderer, asset);
    ImGui::TextDisabled("at %s", pane.auditionAt.c_str());
    const AuditionMix& mix = audition.mix;
    if (editor.sounds.playing == asset.name)
        ImGui::TextDisabled("%.1f m away: falloff %.2f, gain %.2f, pan %+.2f (left %.2f, right %.2f)", mix.distance,
                            mix.falloff, mix.gain, mix.pan, mix.left, mix.right);
    else
        ImGui::TextDisabled("play it to hear it from the camera: fly closer and away, turn left and right");
}

// side: its width in the details column.
void sound_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    SoundPane& pane = ui.browser.sounds;
    if (pane.falloffFor != asset.name) {
        pane.falloff = read_falloff(editor.vfs, asset.name);
        pane.falloffFor = asset.name;
    }
    preview_waveform(editor, asset, side);
    playback_controls(editor, renderer, asset);
    audition_controls(editor, renderer, pane, asset);
}

static const std::vector<Sel>& map_uses(Editor& editor, SoundPane& pane, const Asset& asset) {
    std::string stamp = asset.name + "|" + editor.project.name + "|" + std::to_string(editor.project.history.revision);
    if (pane.usesFor != stamp) {
        pane.uses = editor.project.loaded ? objects_naming(editor.project, asset.name) : std::vector<Sel>{};
        pane.usesFor = stamp;
    }
    return pane.uses;
}
// kEmitterLift above the surface.
static void place_at_view_centre(Editor& editor, Renderer& renderer, const Asset& asset) {
    XMFLOAT3 point = view_point(editor, renderer);
    float position[3] = {point.x, point.y + kEmitterLift, point.z};
    place_emitter(editor, renderer, asset.name, position, "Place emitter " + asset.name);
}
void sound_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    SoundPane& pane = ui.browser.sounds;
    if (asset.metaKnown)
        ImGui::TextDisabled("%.2f s, %s, plays %s", asset.seconds,
                            asset.channels == 1   ? "mono"
                            : asset.channels == 2 ? "stereo"
                                                  : "no audio",
                            asset.audio.c_str());
    if (pane.falloffFor == asset.name) {
        const SoundFalloff& falloff = pane.falloff;
        if (falloff.preset && falloff.full > 0)
            ImGui::TextDisabled("falloff: full volume up to %.1f m, silent from %.1f m", falloff.full, falloff.silent);
        else if (falloff.preset)
            ImGui::TextDisabled("falloff: %.0f %% at 1 m, silent from %.1f m", 100 * falloff_gain(falloff, 1),
                                falloff.silent);
        else
            ImGui::TextDisabled("falloff: no preset, full up to 2 m, then 2 / distance");
        ImGui::TextDisabled("volume factor %.2f, %s", falloff.volumeK, falloff.pan3d ? "panned in 3D" : "not panned");
    }
    ImGui::BeginDisabled(!editor.project.loaded);
    if (ImGui::Button("Place emitter at view centre"))
        place_at_view_centre(editor, renderer, asset);
    const std::vector<Sel>& uses = map_uses(editor, pane, asset);
    std::string select = "Select uses in map (" + std::to_string(uses.size()) + ")";
    if (ImGui::Button(select.c_str()))
        select_set(editor, std::vector<Sel>(uses));
    ImGui::EndDisabled();
    ImGui::TextDisabled("Drag the tile into the 3D view: onto an emitter to set its sound, elsewhere to place one.");
}
void sound_menu(Editor& editor, Renderer& renderer, BrowserUi&, const Asset& asset) {
    if (ImGui::MenuItem("Play"))
        sound_activate(editor, renderer, asset);
    if (ImGui::MenuItem("Place emitter at view centre", nullptr, false, editor.project.loaded))
        place_at_view_centre(editor, renderer, asset);
    if (ImGui::MenuItem("Select uses in map", nullptr, false, editor.project.loaded))
        select_set(editor, objects_naming(editor.project, asset.name));
}
