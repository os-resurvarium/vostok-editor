#include "ui/browser_particles.h"
#include "app/editor.h"
#include "browser/particle_preview.h"
#include "project/effects.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/edit_tools.h"
#include "ui/ui.h"

// kFrameSteps: the steps the framing's peak search plays per call.
static const int kMaxParticlePicture = 1024;
static const float kSlowest = 0.1f, kFastest = 4;
static const int kFrameSteps = 60;

// Null before the pane has shown one.
static const FxEffect* shown_effect(const Renderer& renderer, const Asset& asset) {
    const ParticlePreview& preview = renderer.particlePreview;
    return preview.name == asset.name ? preview.effect : nullptr;
}

// The peak: the step with the most particles in the effect's first seconds. Returns its time.
static float frame_effect(ParticlePane& pane, const FxEffect& effect) {
    FxPeakSearch search;
    fx_peak_start(search, &effect.fx, kPreviewSeed);
    while (!fx_peak_step(search, kFrameSteps)) {
    }
    particle_frame(pane.orbit, search.best);
    return search.bestTime;
}
// While the render clock stands (headless runs) it shows the peak instead of playing, so pictures repeat exactly.
void particle_pane_follow(Editor& editor, Renderer& renderer, ParticlePane& pane, const Asset& asset) {
    ParticlePreview& preview = renderer.particlePreview;
    if (particle_preview_show(editor.vfs, renderer, preview, asset.name))
        pane.hidden.assign(preview.effect->fx.emitters.size(), 0);
    if (pane.framedFor != asset.name) {
        float peak = frame_effect(pane, *preview.effect);
        pane.framedFor = asset.name;
        if (renderer.clockStopped)
            particle_preview_seek(preview, peak);
    }
    if (pane.playing && !renderer.clockStopped)
        particle_preview_play(preview, ImGui::GetIO().DeltaTime * pane.speed, pane.loop);
}
static void background_colour(Editor& editor, Renderer& renderer, PreviewBackground background, float colour[4]) {
    if (background == PB_MAP && editor.project.loaded) {
        FrameLight light = frame_light(editor.project, renderer);
        float fog[4] = {light.fog.x, light.fog.y, light.fog.z, 1};
        memcpy(colour, fog, sizeof fog);
        return;
    }
    memcpy(colour, studio_light(background).background, 4 * sizeof(float));
}

void particle_activate(Editor& editor, Renderer& renderer, const Asset& asset) {
    if (!editor.project.loaded)
        return;
    XMFLOAT3 centre = view_centre_point(editor, renderer);
    float position[3] = {centre.x, centre.y, centre.z};
    place_effect(editor, renderer, asset.name, position, "Place effect " + asset.name);
}

static void pane_labels(const ParticlePreview& preview, ImVec2 origin) {
    char text[96];
    snprintf(text, sizeof text, "%.2f s   %d particles (%d drawn)", preview.run.time, fx_count(preview.run),
             preview.drawn);
    ImGui::GetWindowDrawList()->AddText({origin.x + 4, origin.y + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), text);
}
// Dragging the time scrubs: the effect is played to that time.
static void playback_controls(ParticlePreview& preview, ParticlePane& pane) {
    if (ImGui::Button(pane.playing ? "Pause" : "Play"))
        pane.playing = !pane.playing;
    ImGui::SameLine();
    if (ImGui::Button("Restart"))
        particle_preview_seek(preview, 0);
    ImGui::SameLine();
    theme::toggle("loop", &pane.loop);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::SliderFloat("##speed", &pane.speed, kSlowest, kFastest, "speed %.2fx", ImGuiSliderFlags_Logarithmic);
    float length = preview.effect ? fx_length(preview.effect->fx) : 1;
    float time = std::min(preview.run.time, length);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##time", &time, 0, length, "%.2f s")) {
        pane.playing = false;  // scrubbing pauses
        particle_preview_seek(preview, time);
    }
}
static void view_options(Editor& editor, ParticlePane& pane) {
    theme::toggle("bounds", &pane.bounds);
    ImGui::SameLine();
    theme::toggle("grid", &pane.grid);
    ImGui::SameLine();
    static const char* const kBackgrounds[] = {"dark", "sky", "map"};
    int background = (int)pane.background;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Combo("##background", &background, kBackgrounds, editor.project.loaded ? 3 : 2))
        pane.background = (PreviewBackground)background;
}

// side: its width in the details column.
void particle_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    ParticlePane& pane = ui.browser.particles;
    ParticlePreview& preview = renderer.particlePreview;
    particle_pane_follow(editor, renderer, pane, asset);
    ParticleView view;
    view.orbit = pane.orbit;
    view.grid = pane.grid;
    view.bounds = pane.bounds;
    view.hidden = &pane.hidden;
    background_colour(editor, renderer, pane.background, view.background);
    int pixels = std::clamp((int)side / 32 * 32, 64, kMaxParticlePicture);
    ID3D11ShaderResourceView* picture = particle_preview_draw(editor.log, renderer, preview, view, pixels);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)picture, {side, side});
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("particle preview", {side, side},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    if (orbit_mouse(pane.orbit, side, nullptr))
        pane.framedFor.clear();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("drag: turn, middle drag: pan, wheel: zoom, double-click: frame again");
    pane_labels(preview, origin);
    playback_controls(preview, pane);
    view_options(editor, pane);
}

// What of this effect the preview does not play, with how often the effect uses it.
static void honesty_line(const FxEffect& effect) {
    if (effect.fx.unplayed.empty()) {
        ImGui::TextDisabled("The preview plays every action of this effect.");
        return;
    }
    std::string text = "Not played in this preview: ";
    bool first = true;
    for (const auto& [what, count] : effect.fx.unplayed) {
        text += (first ? "" : ", ") + what + " (" + std::to_string(count) + ")";
        first = false;
    }
    theme::warning("%s", text.c_str());
}
static void emitter_list(const FxEffect& effect, const FxRun& run, ParticlePane& pane) {
    std::string label = "Emitters (" + std::to_string(effect.fx.emitters.size()) + ")###emitters";
    if (!ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    for (size_t emitter = 0; emitter < effect.fx.emitters.size() && emitter < pane.hidden.size(); emitter++) {
        const FxEmitter& data = effect.fx.emitters[emitter];
        ImGui::PushID((int)emitter);
        bool shown = !pane.hidden[emitter];
        if (ImGui::Checkbox("##on", &shown))
            pane.hidden[emitter] = shown ? 0 : 1;
        ImGui::SameLine();
        const char* how = data.trail                  ? "trail: not drawn, as in the game"
                          : fx_drawn(effect, emitter) ? ""
                                                      : "nothing to draw";
        ImGui::Text("%s  %d", data.name.c_str(),
                    emitter < run.particles.size() ? (int)run.particles[emitter].size() : 0);
        if (*how) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", how);
        }
        if (ImGui::Selectable(("    " + data.material).c_str()))
            ImGui::SetClipboardText(data.material.c_str());
        ImGui::PopID();
    }
    ImGui::TreePop();
}
// Read once from gameplay/game.options.
static void weapon_list(Editor& editor, ParticlePane& pane, const Asset& asset) {
    if (!pane.weaponsRead) {
        if (ImGui::Button("Find weapon uses")) {
            pane.weapons = weapon_effects(editor.vfs);
            pane.weaponsRead = true;
        }
        return;
    }
    auto found = pane.weapons.find(asset.name);
    if (found == pane.weapons.end()) {
        ImGui::TextDisabled("no weapon or weapon module names it");
        return;
    }
    std::string label = "Used by " + std::to_string(found->second.size()) + " weapons and modules###weapons";
    if (ImGui::TreeNode(label.c_str())) {
        for (const std::string& owner : found->second)
            ImGui::TextDisabled("%s", owner.c_str());
        ImGui::TreePop();
    }
}
static const std::vector<Sel>& map_uses(Editor& editor, ParticlePane& pane, const Asset& asset) {
    std::string stamp = asset.name + "|" + editor.project.name + "|" + std::to_string(editor.project.history.revision);
    if (pane.usesFor != stamp) {
        pane.uses = editor.project.loaded ? objects_naming(editor.project, asset.name) : std::vector<Sel>{};
        pane.usesFor = stamp;
    }
    return pane.uses;
}
static void effect_actions(Editor& editor, Renderer& renderer, ParticlePane& pane, const Asset& asset) {
    ImGui::BeginDisabled(!editor.project.loaded);
    if (theme::primary_button("Place at view centre"))
        particle_activate(editor, renderer, asset);
    ImGui::SameLine();
    const std::vector<Sel>& uses = map_uses(editor, pane, asset);
    std::string select = "Select uses in map (" + std::to_string(uses.size()) + ")";
    if (ImGui::Button(select.c_str()))
        select_set(editor, std::vector<Sel>(uses));
    ImGui::EndDisabled();
    ImGui::TextDisabled(
        "Drag the tile into the 3D view: onto an anomaly spot to set its effect, elsewhere to place it.");
    ImGui::TextDisabled("Preview in game: not available (the live link writes only the environment; README).");
}
void particle_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    const FxEffect* effect = shown_effect(renderer, asset);
    if (!effect)
        return;  // the pane shows it first
    if (!effect->fx.found) {
        theme::warning("The effect file cannot be read.");
        return;
    }
    honesty_line(*effect);
    effect_actions(editor, renderer, ui.browser.particles, asset);
    emitter_list(*effect, renderer.particlePreview.run, ui.browser.particles);
    weapon_list(editor, ui.browser.particles, asset);
}
void particle_menu(Editor& editor, Renderer& renderer, BrowserUi&, const Asset& asset) {
    if (ImGui::MenuItem("Place at view centre", nullptr, false, editor.project.loaded))
        particle_activate(editor, renderer, asset);
    if (ImGui::MenuItem("Select uses in map", nullptr, false, editor.project.loaded))
        select_set(editor, objects_naming(editor.project, asset.name));
}
// The preview's picture while the pane plays this effect; null: the thumbnail.
ID3D11ShaderResourceView* particle_live_picture(Renderer& renderer, const Asset& asset) {
    const ParticlePreview& preview = renderer.particlePreview;
    return preview.name == asset.name ? preview.target.srv : nullptr;
}
