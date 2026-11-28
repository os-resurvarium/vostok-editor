#include "ui/ui.h"
#include "ui/panel_titles.h"
#include "app/editor.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/viewport.h"
#ifndef VOSTOK_RELEASE
#include "project/live_link.h"
#endif

// View only: the sun strength is the plain "Lit" view's; "Lit (game)" uses the game's sun.
static void lighting_view(Renderer& renderer) {
    theme::toggle("auto exposure", &renderer.view.autoEv);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(120));
    ImGui::DragFloat("EV", &renderer.view.ev, 0.05f, 0, 20, "%.2f");
    if (!renderer.view.gameLook) {
        ImGui::SetNextItemWidth(theme::px(150));
        ImGui::DragFloat("sun strength (view)", &renderer.view.sunStrength, 0.05f, 0, 20);
    }
    ImGui::SetNextItemWidth(theme::px(150));
    if (ImGui::DragFloat("sun azimuth offset (view)", &renderer.view.azOffset, 1, -360, 360))
        renderer.shadowDirty = true;
}

static bool environment_047(Project& project, bc::Node& environment) {
    bool changed = false;
    static const struct {
        const char* title;
        std::vector<const char*> keys;
    } groups[] = {{"Sun",
                   {"sun_elevation", "sun_azimuth", "sun_color", "sun_intensity", "sun_intensity_r2", "use_sun_shadows",
                    "sun_shadow_transparency", "sun_shadow_filter_radius", "sun_dir_vs_normal_factor"}},
                  {"Ambient (height based)",
                   {"use_height_based_ambient", "height_based_ambient_high_color", "height_based_ambient_low_color",
                    "height_based_ambient_high_limit", "height_based_ambient_low_limit", "height_based_ambient_power",
                    "environment_probes_diffuse_intensity_multiplier",
                    "environment_probes_specular_intensity_multiplier", "ao_radius", "ao_saturation"}},
                  {"Fog",
                   {"mie_fog_density", "mie_fog_color", "mie_fog_near_distance", "mie_fog_far_distance",
                    "mie_fog_base_height", "mie_fog_falloff_height", "mie_fog_bias", "mie_fog_sun_color_falloff",
                    "rayleigh_fog_density", "rayleigh_fog_near_distance", "rayleigh_fog_far_distance"}},
                  {"Sky and clouds",
                   {"use_sky_clouds", "sky_clouds_texture", "sky_clouds_color", "sky_clouds_color_multiplier",
                    "sky_clouds_sunlight", "sky_clouds_skylight", "sky_clouds_rotation", "sky_clouds_rounds_per_minute",
                    "use_stratosphere", "stratosphere_texture", "stratosphere_intensity_multiplier",
                    "stratosphere_rotation", "atmosphere_rayleighSun_multiplier", "atmosphere_mieSun_multiplier"}},
                  {"Grade and lens",
                   {"use_color_grading_texture", "color_grading_texture", "blueshift", "vignette_effect_power",
                    "bloom_intensity", "bloom_ratio", "eye_adaptation_speed", "use_image_grain",
                    "image_grain_intensity", "god_rays_intensity", "use_sharpen", "sharpen_amount"}},
                  {"Wind", {"wind_direction", "wind_strength_r2"}}};
    ImGui::TextDisabled("0.47 environment. The plain view shows its fog and sky colours (approximate).");
    for (auto& group : groups)
        if (ImGui::TreeNodeEx(group.title, strcmp(group.title, "Sun") && strcmp(group.title, "Fog")
                                               ? 0
                                               : ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const char* key : group.keys)
                if (bc::Node* property = environment.child(key))
                    changed |= edit_node(project, *property, key);
            ImGui::TreePop();
        }
    return changed;
}

#ifdef VOSTOK_RELEASE
static bool live_writes(const Editor&, const bc::Node&) {
    return false;
}
static void live_push_changed(Editor&, const bc::Node* = nullptr) {}
#else
static bool live_writes(const Editor& editor, const bc::Node& property) {
    return editor.live.process && editor.live.layout.count(property.name) > 0;
}
static void live_push_changed(Editor& editor, const bc::Node* only = nullptr) {
    if (editor.live.pushOnChange)
        live_push(editor.project, editor.live, only);
}
#endif

// The 0.69 environment fields most maps change, with plain names; "all environment properties" lists every field.
static const std::pair<const char*, const char*> kEnvironmentFields[] = {
    {"sun_elevation", "sun height (degrees)"},
    {"sun_azimuth", "sun direction (degrees)"},
    {"sun_intensity_r2", "sun strength"},
    {"use_sun", "sun on"},
    {"use_sun_shadows", "sun shadows"},
    {"sun_tint", "sun colour"},
    {"sky_intensity", "sky strength"},
    {"sky_tint", "sky colour"},
    {"fog_density", "fog density"},
    {"fog_tint", "fog colour"},
    {"min_auto_exposure_value", "darkest exposure (EV)"},
    {"max_auto_exposure_value", "brightest exposure (EV)"},
    {"use_rain", "rain"},
    {"sky_clouds_texture", "cloud texture"},
};

static void environment_section(Editor& editor, Renderer& renderer) {
    bc::Node* environment = env_node(editor.project);
    if (!environment) {
        ImGui::TextDisabled("no environment object");
        return;
    }
    theme::section_header("Map environment (saved)");
    bool changed = false;
    if (environment->child("mie_fog_density"))
        changed |= environment_047(editor.project, *environment);
    else
        for (auto [key, label] : kEnvironmentFields)
            if (bc::Node* property = environment->child(key)) {
                changed |= edit_node(editor.project, *property, label);
                ImGui::SetItemTooltip("%s", key);  // the game's own name of the field
            }
    // In the developer build green ones are known to the game and can be written into it live.
    if (ImGui::TreeNode("all environment properties")) {
        for (auto& property : environment->kids) {
            bool live = live_writes(editor, property);
            if (live)
                ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(theme::OK));
            if (edit_node(editor.project, property, property.name)) {
                changed = true;
                live_push_changed(editor, &property);
            }
            if (live)
                ImGui::PopStyleColor();
        }
        ImGui::TreePop();
    }
    if (changed) {
        editor.project.dirty = true;
        renderer.shadowDirty = true;
        live_push_changed(editor);
    }
}

#ifndef VOSTOK_RELEASE
static void live_link_section(Editor& editor) {
    if (!ImGui::CollapsingHeader("Live link: the running test copy", ImGuiTreeNodeFlags_DefaultOpen))
        return;
    ImGui::TextWrapped(
        "Load the same map in the test copy (lobby: lobby_scene/day), then Attach. Every environment change "
        "here is written into the game at once (green = known to the game's environment); Save / Bake keep "
        "it.");
    if (ImGui::Button(editor.live.process ? "Re-attach" : "Attach")) {
        live_load_layout(editor.settings, editor.live);
        live_attach(editor.settings, editor.project, editor.live);
    }
    ImGui::SameLine();
    if (ImGui::Button("Push all now"))
        editor.log.status = "live: " + std::to_string(live_push(editor.project, editor.live)) + " fields written";
    ImGui::SameLine();
    theme::toggle("push on change", &editor.live.pushOnChange);
    ImGui::SameLine();
    if (editor.live.process && ImGui::Button("Detach"))
        live_detach(editor.live);
    if (ImGui::Button("Open the in-game editor in the test copy (F8 in game)") && editor.settings.wsOpen >= 0 &&
        !editor.settings.workspaces[editor.settings.wsOpen].install.empty()) {
        // A second copy of the editor with --inject loads the in-game editor into the test copy.
        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --tools \"" + editor.settings.root.wstring() +
                           L"\" --inject \"" +
                           fs::u8path(editor.settings.workspaces[editor.settings.wsOpen].install).wstring() + L"\"";
        STARTUPINFOW startup{sizeof startup};
        PROCESS_INFORMATION process{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
            WaitForSingleObject(process.hProcess, 20000);
            DWORD exitCode = 1;
            GetExitCodeProcess(process.hProcess, &exitCode);
            editor.log.status = exitCode == 0 ? "in-game editor loaded: press F8 in the game"
                                              : "in-game editor not loaded (" + std::to_string(exitCode) + ")";
            CloseHandle(process.hProcess);
            CloseHandle(process.hThread);
        }
    }
    ImGui::TextDisabled("%s", editor.live.status.c_str());
}
#endif

static void lighting_check_section(Editor& editor, Renderer& renderer, UiState& ui) {
    if (!ImGui::CollapsingHeader("Lighting check", ImGuiTreeNodeFlags_DefaultOpen))
        return;
    if (theme::toggle("colour meshes by probe coverage", &renderer.view.lightCheck) && renderer.view.lightCheck)
        ui.checkNow = true;
    ImGui::SameLine();
    if (ImGui::SmallButton("run check"))
        ui.checkNow = true;
    for (size_t issueIndex = 0; issueIndex < ui.issues.size() && issueIndex < 300; issueIndex++) {
        ImGui::PushID((int)issueIndex);
        if (issueIndex == 0)
            ImGui::TextWrapped("%s", ui.issues[0].what.c_str());
        else if (ImGui::Selectable(ui.issues[issueIndex].what.c_str()) && ui.issues[issueIndex].at.valid()) {
            editor.sel = ui.issues[issueIndex].at;
            frame_selection(editor, renderer);
        }
        ImGui::PopID();
    }
}

void ui_lighting(Editor& editor, Renderer& renderer, UiState& ui, float displayWidth, float displayHeight, float top) {
    ImGui::SetNextWindowPos({displayWidth - 420, top + (displayHeight - top) * 0.62f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(420), (displayHeight - top) * 0.38f}, ImGuiCond_FirstUseEver);
    bool shown = ImGui::Begin(kLightingTitle);
    if (shown && !editor.project.loaded)
        ImGui::TextDisabled("No map open");
    else if (shown) {
        ImGui::PushItemWidth(theme::value_width(ImGui::GetContentRegionAvail().x));
        lighting_view(renderer);
        environment_section(editor, renderer);
#ifndef VOSTOK_RELEASE
        live_link_section(editor);
#endif
        lighting_check_section(editor, renderer, ui);
        ImGui::PopItemWidth();
    }
    ImGui::End();
}
