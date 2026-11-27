// A spot is client objects that share one full_name prefix: one timeout_anomaly_core per kind, linked to its
// damage zone, detector zone and artefact container, plus collision geometries shared by the kinds.
#include "game/anomalies.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "project/project.h"
#include "render/materials.h"
#include "render/particles.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"
#include "ui/ui.h"

// Only the nearest this many spots play their effects.
static const int kAnomMax = 12;
static const char* kAnomState[] = {"charging (artefact forming)", "active (damage)", "artefact ready", "destruction"};
// The core's particle fields each state plays ("": none).
static const char* const kStateParticles[4][2] = {{"charging_artefact_particle", ""},
                                                  {"damage_anomaly_particle", "damage_artefact_particle"},
                                                  {"artefact_state_anomaly_particle", ""},
                                                  {"destruction_state_particle", ""}};
// The smallest radius (m) within which a dropped effect lands on a spot.
static const float kDropRadius = 2;

// ".../<spot>/<part>/<part>" -> ".../<spot>"; "" when there are too few parts.
static std::string anom_prefix(const std::string& full) {
    size_t lastSlash = full.rfind('/');
    if (lastSlash == std::string::npos || lastSlash == 0)
        return "";
    size_t prevSlash = full.rfind('/', lastSlash - 1);
    return prevSlash == std::string::npos ? "" : full.substr(0, prevSlash);
}

// Changes when objects are added to or removed from the client or zone list.
static size_t anom_count(Project& project) {
    size_t count = 0;
    for (int listIndex : {L_CLIENT, L_ZONE})
        if (bc::Node* listNode = list_node(project, listIndex))
            count += listNode->kids.size() * (listIndex + 1);
    return count;
}

void anom_scan(Project& project, Anomalies& anomalies) {
    anomalies.spots.clear();
    bc::Node* clients = list_node(project, L_CLIENT);
    anomalies.scannedFor = project.name;
    anomalies.scannedCount = anom_count(project);
    if (!clients)
        return;

    std::unordered_map<std::string, AnomRef> byName;
    std::unordered_map<std::string, int> spotOf;
    for (int listIndex : {L_ZONE, L_CLIENT})
        if (bc::Node* listNode = list_node(project, listIndex))
            for (int index = 0; index < (int)listNode->kids.size(); index++)
                byName[gets(&listNode->kids[index], "full_name")] = {listIndex, index};

    // Resolves a core's link field (its resolved_path) to an object.
    auto link = [&](const bc::Node* core, const char* key) {
        const bc::Node* linkNode = core->child(key);
        auto it = byName.find(gets(linkNode, "resolved_path"));
        return linkNode && it != byName.end() ? it->second : AnomRef{};
    };

    // Each anomaly core adds a kind to the spot of its prefix.
    for (int index = 0; index < (int)clients->kids.size(); index++) {
        const bc::Node& object = clients->kids[index];
        if (gets(&object, "game_object_type") != "timeout_anomaly_core")
            continue;
        std::string prefix = anom_prefix(gets(&object, "full_name"));
        if (prefix.empty())
            continue;
        auto it = spotOf.find(prefix);
        if (it == spotOf.end()) {
            it = spotOf.emplace(prefix, (int)anomalies.spots.size()).first;
            anomalies.spots.push_back({prefix});
        }
        std::string name = gets(&object, "name");
        AnomKind kind;
        kind.kind = name.rfind("timeout_anomaly_", 0) == 0 ? name.substr(16) : name;
        kind.core = index;
        kind.zone = link(&object, "damage_zone");
        kind.detector = link(&object, "detector_zone");
        AnomRef container = link(&object, "artefact_container");
        kind.container = container.list == L_CLIENT ? container.index : -1;
        anomalies.spots[it->second].kinds.push_back(kind);
    }

    // Every object under a spot's prefix is one of its parts; find the two collision geometries among them.
    for (auto& [full, ref] : byName) {
        auto it = spotOf.find(anom_prefix(full));
        if (it == spotOf.end())
            continue;
        AnomSpot& spot = anomalies.spots[it->second];
        spot.parts.push_back(ref);
        if (ref.list != L_CLIENT)
            continue;
        std::string partName = gets(&clients->kids[ref.index], "name");
        if (partName == "anomaly_collision")
            spot.collision = ref.index;
        else if (partName == "anomaly_detector_collision")
            spot.detectCollision = ref.index;
    }
    for (auto& spot : anomalies.spots)
        std::sort(spot.kinds.begin(), spot.kinds.end(),
                  [](const AnomKind& left, const AnomKind& right) { return left.kind < right.kind; });
}

static void anom_sync(Project& project, Anomalies& anomalies) {
    if (anomalies.scannedFor != project.name || anomalies.scannedCount != anom_count(project))
        anom_scan(project, anomalies);
}

// The position of its first anomaly core.
static XMFLOAT3 anom_pos(const Project& project, const AnomSpot& spot) {
    float position[3] = {0, 0, 0};
    if (!spot.kinds.empty())
        getv(obj(project, L_CLIENT, spot.kinds[0].core), "position", position);
    return {position[0], position[1], position[2]};
}

// meshes[0] scale and position; type 0 sphere, 2 cylinder.
static bool anom_shape(Project& project, int collision, float* scale, float* offset) {
    bc::Node* mesh = obj(project, L_CLIENT, collision) ? obj(project, L_CLIENT, collision)->get("meshes.0") : nullptr;
    return mesh && getv(mesh, "scale", scale) && (getv(mesh, "position", offset), true);
}

static void ring(Renderer& renderer, XMFLOAT3 centre, float radius, uint32_t colour) {
    for (int segment = 0; segment < 32; segment++) {
        float startAngle = segment * XM_2PI / 32;
        float endAngle = (segment + 1) * XM_2PI / 32;
        line(renderer, {centre.x + cosf(startAngle) * radius, centre.y, centre.z + sinf(startAngle) * radius},
             {centre.x + cosf(endAngle) * radius, centre.y, centre.z + sinf(endAngle) * radius}, colour);
    }
}

// The chosen kind, else the spot's first (nullptr when it has none).
static const AnomKind* anom_kind(const Anomalies& anomalies, const AnomSpot& spot) {
    for (auto& kind : spot.kinds)
        if (kind.kind == anomalies.kind)
            return &kind;
    return spot.kinds.empty() ? nullptr : &spot.kinds[0];
}

// render_scene calls it while it collects the marker lines.
void anomaly_lines(Project& project, Anomalies& anomalies, Renderer& renderer, FXMVECTOR camPos) {
    if (!anomalies.zoneOutlines || !project.loaded)
        return;
    anom_sync(project, anomalies);
    for (int spotIndex = 0; spotIndex < (int)anomalies.spots.size(); spotIndex++) {
        auto& spot = anomalies.spots[spotIndex];
        XMFLOAT3 position = anom_pos(project, spot);
        bool selected = spotIndex == anomalies.spot;
        if (!selected && XMVectorGetX(XMVector3Length(XMLoadFloat3(&position) - camPos)) > kMarkerDist * 2)
            continue;

        // Damage volume: a cylinder (two circles and four vertical lines); yellow when the spot is selected.
        float shapeScale[3] = {4, 2, 4}, shapeOffset[3] = {0, 0, 0};
        if (anom_shape(project, spot.collision, shapeScale, shapeOffset)) {
            uint32_t colour = rgba(selected ? XMFLOAT3{1, 0.9f, 0.2f} : XMFLOAT3{1, 0.35f, 0.15f});
            float bottomY = position.y + shapeOffset[1] - shapeScale[1] * 0.5f;
            float topY = position.y + shapeOffset[1] + shapeScale[1] * 0.5f;
            ring(renderer, {position.x, bottomY, position.z}, shapeScale[0], colour);
            ring(renderer, {position.x, topY, position.z}, shapeScale[0], colour);
            for (int side = 0; side < 4; side++) {
                float angle = side * XM_PIDIV2;
                line(renderer,
                     {position.x + cosf(angle) * shapeScale[0], bottomY, position.z + sinf(angle) * shapeScale[0]},
                     {position.x + cosf(angle) * shapeScale[0], topY, position.z + sinf(angle) * shapeScale[0]},
                     colour);
            }
        }

        // Detector range: one circle.
        if (anom_shape(project, spot.detectCollision, shapeScale, shapeOffset))
            ring(renderer, {position.x, position.y + shapeOffset[1], position.z}, shapeScale[0],
                 rgba({0.3f, 0.8f, 1}, 0.8f));
    }
}

// The spot whose damage zone covers a point seen from above (its radius, at least kDropRadius, around its position),
// the nearest when several cover it; -1: none.
int anom_spot_at(Project& project, Anomalies& anomalies, XMFLOAT3 point) {
    anom_sync(project, anomalies);
    int nearest = -1;
    float nearestDistance = 1e30f;
    for (int spotIndex = 0; spotIndex < (int)anomalies.spots.size(); spotIndex++) {
        const AnomSpot& spot = anomalies.spots[spotIndex];
        XMFLOAT3 position = anom_pos(project, spot);
        float shapeScale[3] = {0, 0, 0}, shapeOffset[3] = {0, 0, 0};
        anom_shape(project, spot.collision, shapeScale, shapeOffset);
        float distance = hypotf(point.x - position.x, point.z - position.z);
        if (distance <= std::max(shapeScale[0], kDropRadius) && distance < nearestDistance) {
            nearest = spotIndex;
            nearestDistance = distance;
        }
    }
    return nearest;
}
// Sets the first particle field of the shown state on the shown kind's core; false when there is no such field.
bool anom_set_particle(Project& project, Anomalies& anomalies, int spotIndex, const std::string& name) {
    if (spotIndex < 0 || spotIndex >= (int)anomalies.spots.size())
        return false;
    const AnomKind* kind = anom_kind(anomalies, anomalies.spots[spotIndex]);
    bc::Node* core = kind ? obj(project, L_CLIENT, kind->core) : nullptr;
    bc::Node* field = core ? core->child(kStateParticles[anomalies.state][0]) : nullptr;
    if (!field)
        return false;
    begin_command(project, "Set anomaly particle");
    field->set_text(name);
    anomalies.spot = spotIndex;
    return true;
}

// Called after the transparent passes of the plain view.
void anomalies_draw(Editor& editor, Renderer& renderer, FXMMATRIX view, FXMVECTOR camPos, float dt) {
    renderer.particles.drawn = 0;
    if (!editor.anomalies.playEffects || !editor.project.loaded) {
        renderer.particles.runs.clear();
        return;
    }
    anom_sync(editor.project, editor.anomalies);
    particles_begin(renderer.particles);

    // The spots within range, nearest first; the selected spot always comes first.
    std::vector<std::pair<float, int>> nearby;
    for (int spotIndex = 0; spotIndex < (int)editor.anomalies.spots.size(); spotIndex++) {
        XMFLOAT3 position = anom_pos(editor.project, editor.anomalies.spots[spotIndex]);
        float dist = XMVectorGetX(XMVector3Length(XMLoadFloat3(&position) - camPos));
        if (dist < editor.anomalies.effectDistance || spotIndex == editor.anomalies.spot)
            nearby.push_back({spotIndex == editor.anomalies.spot ? -1 : dist, spotIndex});
    }
    std::sort(nearby.begin(), nearby.end());

    for (int rank = 0; rank < (int)nearby.size() && rank < kAnomMax; rank++) {
        const AnomSpot& spot = editor.anomalies.spots[nearby[rank].second];
        const AnomKind* kind = anom_kind(editor.anomalies, spot);
        bc::Node* core = kind ? obj(editor.project, L_CLIENT, kind->core) : nullptr;
        if (!core)
            continue;
        XMFLOAT3 position = anom_pos(editor.project, spot);
        for (const char* key : kStateParticles[editor.anomalies.state])
            if (*key)
                fx_want(editor.vfs, renderer, gets(core, key), position);
    }

    // The map's plain particle objects within range.
    if (bc::Node* clients = list_node(editor.project, L_CLIENT))
        for (auto& instance : editor.project.inst)
            if (instance.list == L_CLIENT && instance.type == "particle" &&
                XMVectorGetX(XMVector3Length(XMLoadFloat3(&instance.pos) - camPos)) < editor.anomalies.effectDistance)
                fx_want(editor.vfs, renderer, gets(&clients->kids[instance.index], "particle_name"), instance.pos);

    renderer.particles.drawn = particles_end(editor.log, renderer, view, dt);
}

// role: "core", "zone", "detector" or the container. Values the objects do not share show as mixed; a change sets
// it on all. True when it changed.
static bool anom_field(Project& project, const Anomalies& anomalies, const char* role, const char* key,
                       const char* label = nullptr) {
    std::vector<bc::Node*> nodes;
    for (int spotIndex = 0; spotIndex < (int)anomalies.spots.size(); spotIndex++) {
        if (!anomalies.applyToAll && spotIndex != anomalies.spot)
            continue;
        for (auto& kind : anomalies.spots[spotIndex].kinds) {
            if (kind.kind != anomalies.kind)
                continue;
            AnomRef ref = !strcmp(role, "core")       ? AnomRef{L_CLIENT, kind.core}
                          : !strcmp(role, "zone")     ? kind.zone
                          : !strcmp(role, "detector") ? kind.detector
                                                      : AnomRef{L_CLIENT, kind.container};
            if (bc::Node* object = obj(project, ref.list, ref.index))
                if (bc::Node* child = object->child(key))
                    nodes.push_back(child);
        }
    }
    if (nodes.empty())
        return false;

    ImGui::PushID(role);
    bool changed = edit_nodes(project, nodes, label ? label : key);
    ImGui::PopID();
    if (changed)
        project.dirty = true;
    return changed;
}

static void anom_move(Project& project, Vfs& vfs, Renderer& renderer, AnomSpot& spot, const float* delta) {
    for (auto& ref : spot.parts)
        if (bc::Node* object = obj(project, ref.list, ref.index)) {
            float position[3];
            if (getv(object, "position", position)) {
                position[0] += delta[0];
                position[1] += delta[1];
                position[2] += delta[2];
                setv(object, "position", position);
                refresh(project, vfs, renderer, ref.list, ref.index);
            }
        }
    project.dirty = true;
}

static void anom_ui_preview(Anomalies& anomalies, Renderer& renderer, const std::set<std::string>& kinds) {
    theme::section_header("Preview");
    ImGui::Checkbox("zone outlines", &anomalies.zoneOutlines);
    ImGui::SameLine();
    ImGui::Checkbox("play effects", &anomalies.playEffects);
    ImGui::SetNextItemWidth(theme::px(150));
    if (ImGui::BeginCombo("kind shown", anomalies.kind)) {
        for (auto& kind : kinds)
            if (ImGui::Selectable(kind.c_str(), kind == anomalies.kind))
                snprintf(anomalies.kind, sizeof anomalies.kind, "%s", kind.c_str());
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(theme::px(220));
    ImGui::Combo("state", &anomalies.state, kAnomState, 4);
    ImGui::SetNextItemWidth(theme::px(110));
    ImGui::DragFloat("distance (m)", &anomalies.effectDistance, 1, 5, 500, "%.0f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(theme::px(90));
    ImGui::DragFloat("brightness", &renderer.particles.gain, 0.02f, 0.05f, 20, "%.2f");
    ImGui::TextDisabled("%d effects, %d particles. Simplified player: timing and shapes are approximate.",
                        (int)renderer.particles.runs.size(), renderer.particles.drawn);
    for (const SceneEffect& playing : renderer.particles.runs)
        if (!playing.effect->fx.found || playing.effect->fx.emitters.empty()) {
            ImGui::TextColored(theme::vec(theme::ACCENT), "%s: %s", playing.name.c_str(),
                               playing.effect->fx.found ? "nothing the preview can draw" : "particle file not found");
            break;
        }
}

static void anom_ui_effects(Editor& editor, UiState& ui) {
    // List the game's particle effects once: "particles/<name>.particle" -> "<name>".
    if (ui.fxNames.empty()) {
        for (auto& [path, entry] : editor.vfs.files)
            if (path.rfind("particles/", 0) == 0 && path.size() > 19 &&
                path.compare(path.size() - 9, 9, ".particle") == 0)
                ui.fxNames.push_back(path.substr(10, path.size() - 19));
        std::sort(ui.fxNames.begin(), ui.fxNames.end());
    }
    for (const char* key : {"charging_artefact_particle", "damage_anomaly_particle", "damage_artefact_particle",
                            "artefact_state_anomaly_particle", "destruction_state_particle"}) {
        anom_field(editor.project, editor.anomalies, "core", key);
        ImGui::SameLine();
        ImGui::PushID(key);
        if (ImGui::BeginCombo("##pick", "", ImGuiComboFlags_NoPreview)) {
            for (auto& name : ui.fxNames)
                if (name.find("artifact") != std::string::npos || name.find("anomal") != std::string::npos)
                    if (ImGui::Selectable(name.c_str())) {
                        begin_command(editor.project, std::string("Set ") + key);
                        for (int spotIndex = 0; spotIndex < (int)editor.anomalies.spots.size(); spotIndex++)
                            if (editor.anomalies.applyToAll || spotIndex == editor.anomalies.spot)
                                for (auto& kind : editor.anomalies.spots[spotIndex].kinds)
                                    if (kind.kind == editor.anomalies.kind)
                                        if (bc::Node* object = obj(editor.project, L_CLIENT, kind.core))
                                            if (bc::Node* child = object->child(key))
                                                child->set_text(name);
                    }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
}

static void anom_ui_settings(Editor& editor, UiState& ui) {
    theme::section_header("Settings");
    ImGui::Checkbox("apply to every spot (off: only the selected one)", &editor.anomalies.applyToAll);
    if (!editor.anomalies.applyToAll && editor.anomalies.spot < 0)
        ImGui::TextDisabled("select a spot in the list below");
    ImGui::PushItemWidth(170);
    if (ImGui::TreeNodeEx("damage", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const char* key :
             {"damage_type", "game_effect_on_inside", "hit_amount_on_center", "hit_amount_on_bound", "min_hit",
              "max_hit", "hit_interval", "interval_in_msec", "continuous_hit", "hit_armor_piercing"})
            anom_field(editor.project, editor.anomalies, "zone", key);
        ImGui::TreePop();
    }
    if (ImGui::TreeNodeEx("timing and artefact", ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const char* key :
             {"charging_state_timeout", "damage_state_timeout", "destruction_particle_stop_delay", "artefact_dict_id"})
            anom_field(editor.project, editor.anomalies, "core", key);
        anom_field(editor.project, editor.anomalies, "container", "artefacts_search_time_sec");
        anom_field(editor.project, editor.anomalies, "container", "artefacts_cooldown_time_sec");
        ImGui::TreePop();
    }
    if (ImGui::TreeNodeEx("effects (particle names)", ImGuiTreeNodeFlags_DefaultOpen)) {
        anom_ui_effects(editor, ui);
        ImGui::TreePop();
    }
    ImGui::PopItemWidth();
}

// Each drag is one command, begun before its first change.
static void anom_ui_spot(Editor& editor, Renderer& renderer, AnomSpot& spot) {
    XMFLOAT3 position = anom_pos(editor.project, spot);
    float newPos[3] = {position.x, position.y, position.z};
    ImGui::TextWrapped("%s", spot.path.c_str());
    bool moved = ImGui::DragFloat3("position (all parts)", newPos, 0.05f);
    if (ImGui::IsItemActivated())
        begin_command(editor.project, "Move anomaly");
    if (moved) {
        float delta[3] = {newPos[0] - position.x, newPos[1] - position.y, newPos[2] - position.z};
        anom_move(editor.project, editor.vfs, renderer, spot, delta);
    }
    float shapeScale[3], shapeOffset[3];
    if (anom_shape(editor.project, spot.collision, shapeScale, shapeOffset)) {
        float radiusHeight[2] = {shapeScale[0], shapeScale[1]};
        bool resized = ImGui::DragFloat2("damage radius, height", radiusHeight, 0.05f, 0.2f, 100);
        if (ImGui::IsItemActivated())
            begin_command(editor.project, "Anomaly damage size");
        if (resized) {
            float scale[3] = {radiusHeight[0], radiusHeight[1], radiusHeight[0]};
            setv(obj(editor.project, L_CLIENT, spot.collision)->get("meshes.0"), "scale", scale);
            editor.project.dirty = true;
        }
    }
    if (anom_shape(editor.project, spot.detectCollision, shapeScale, shapeOffset)) {
        float radius = shapeScale[0];
        bool resized = ImGui::DragFloat("detector radius", &radius, 0.05f, 0.2f, 200);
        if (ImGui::IsItemActivated())
            begin_command(editor.project, "Anomaly detector radius");
        if (resized) {
            float scale[3] = {radius, radius, radius};
            setv(obj(editor.project, L_CLIENT, spot.detectCollision)->get("meshes.0"), "scale", scale);
            editor.project.dirty = true;
        }
    }
}

static void anom_ui_spot_list(Editor& editor, Renderer& renderer) {
    ImGui::BeginChild("spots", {0, 0}, ImGuiChildFlags_Borders);
    for (int spotIndex = 0; spotIndex < (int)editor.anomalies.spots.size(); spotIndex++) {
        auto& spot = editor.anomalies.spots[spotIndex];
        std::string kindList;
        for (auto& kind : spot.kinds)
            kindList += (kindList.empty() ? "" : ", ") + kind.kind;
        size_t lastSlash = spot.path.rfind('/');
        size_t cut =
            lastSlash == std::string::npos || lastSlash == 0 ? std::string::npos : spot.path.rfind('/', lastSlash - 1);
        std::string shortName = cut == std::string::npos ? spot.path : spot.path.substr(cut + 1);
        if (ImGui::Selectable((shortName + "   [" + kindList + "]##" + std::to_string(spotIndex)).c_str(),
                              spotIndex == editor.anomalies.spot)) {
            editor.anomalies.spot = spotIndex;
            if (const AnomKind* kind = anom_kind(editor.anomalies, spot)) {
                select_only(editor, {L_CLIENT, kind->core});
                frame_selection(editor, renderer);
            }
        }
    }
    ImGui::EndChild();
}

void ui_anomalies(Editor& editor, Renderer& renderer, UiState& ui, float width, float top) {
    if (!ui.showAnom)
        return;
    ImGui::SetNextWindowPos({width - 860, top + 30}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(430), theme::px(620)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kAnomaliesTitle, &ui.showAnom)) {
        ImGui::End();
        return;
    }
    anom_sync(editor.project, editor.anomalies);
    std::set<std::string> kinds;
    for (auto& spot : editor.anomalies.spots)
        for (auto& kind : spot.kinds)
            kinds.insert(kind.kind);
    if (!*editor.anomalies.kind && !kinds.empty())
        snprintf(editor.anomalies.kind, sizeof editor.anomalies.kind, "%s", kinds.begin()->c_str());
    ImGui::Text("%d anomaly spots, %d kinds", (int)editor.anomalies.spots.size(), (int)kinds.size());
    if (editor.anomalies.spots.empty()) {
        ImGui::TextWrapped("This map has no timeout_anomaly_core objects.");
        ImGui::End();
        return;
    }
    anom_ui_preview(editor.anomalies, renderer, kinds);
    anom_ui_settings(editor, ui);
    theme::section_header("Spots");
    if (editor.anomalies.spot >= 0 && editor.anomalies.spot < (int)editor.anomalies.spots.size())
        anom_ui_spot(editor, renderer, editor.anomalies.spots[editor.anomalies.spot]);
    anom_ui_spot_list(editor, renderer);
    ImGui::End();
}