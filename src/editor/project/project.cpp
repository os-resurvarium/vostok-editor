#include "project/project.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "game/decals.h"
#include "game/anomalies.h"
#include "project/editor_data.h"
#include "project/prefabs.h"
#include "project/selection.h"
#include "project/visibility.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/textures.h"
#include "tools/picking.h"
#include "tools/terrain_sculpt.h"
#include "tools/viewport.h"

static const char* kListPath[L_COUNT] = {"render_visuals", "collision_objects", "client_objects",
                                         "server_objects.respawn_points", "server_objects.damage_zones"};
const char* const kListName[L_COUNT] = {"Meshes", "Collision", "Lights, sounds and effects", "Respawns",
                                        "Damage zones"};

bc::Node* list_node(Project& project, int list) {
    return project.loaded && list >= 0 && list < L_COUNT ? project.root.get(kListPath[list]) : nullptr;
}
bc::Node* obj(Project& project, int list, int index) {
    bc::Node* listNode = list_node(project, list);
    return (listNode && index >= 0 && index < (int)listNode->kids.size()) ? &listNode->kids[index] : nullptr;
}
static bool is_environment(const bc::Node& object) {
    const bc::Node* type = object.child("game_object_type");
    return type && type->text() == "environment";
}
bc::Node* env_node(Project& project) {
    bc::Node* clients = list_node(project, L_CLIENT);
    if (!clients)
        return nullptr;
    if (project.envIndex >= 0 && project.envIndex < (int)clients->kids.size() &&
        is_environment(clients->kids[project.envIndex]))
        return &clients->kids[project.envIndex];
    for (size_t index = 0; index < clients->kids.size(); index++)
        if (is_environment(clients->kids[index])) {
            project.envIndex = (int)index;
            return &clients->kids[index];
        }
    project.envIndex = -1;
    return nullptr;
}
const bc::Node* list_node(const Project& project, int list) {
    return list_node(const_cast<Project&>(project), list);
}
const bc::Node* obj(const Project& project, int list, int index) {
    return obj(const_cast<Project&>(project), list, index);
}
const bc::Node* env_node(const Project& project) {
    return env_node(const_cast<Project&>(project));
}

// A field the object has keeps its type where the value fits it; a new one gets the value's type.
void set_field(bc::Node& owner, const std::string& key, const std::string& value) {
    bc::Node* field = owner.child(key);
    if (!field) {
        owner.kids.push_back(bc::Node{});
        field = &owner.kids.back();
        field->name = key;
        field->hash = bc::name_hash(key);
    }
    std::vector<float> numbers;
    size_t at = 0;
    bool num = !value.empty();
    while (num && at <= value.size()) {
        size_t comma = value.find(',', at);
        std::string part = value.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        char* end = nullptr;
        float number = strtof(part.c_str(), &end);
        if (part.empty() || *end) {
            num = false;
            break;
        }
        numbers.push_back(number);
        if (comma == std::string::npos)
            break;
        at = comma + 1;
    }
    // The game reads by type, so an existing flag stays a flag and a direction its three numbers.
    bool flag = field->kind() == bc::BOOL || field->kind() == bc::INT;
    if (flag && field->data.empty() &&
        (value == "true" || value == "false" || (num && numbers.size() == 1 && numbers[0] == floorf(numbers[0])))) {
        int number = value == "true" ? 1 : value == "false" ? 0 : (int)numbers[0];
        if (field->kind() == bc::INT)
            field->set_int(number);
        else
            field->val = (uint32_t)number;
        return;
    }
    if (field->vec() && num && numbers.size() >= 2) {
        size_t count = (size_t)field->float_count();
        while (numbers.size() < count)
            numbers.push_back(1);
        memcpy(field->floats(), numbers.data(), 4 * count);
        return;
    }
    if (value == "true" || value == "false") {
        field->type = bc::BOOL;
        field->val = value == "true";
        field->data.clear();
    } else if (num && numbers.size() == 1) {
        field->data.clear();
        field->set_float(numbers[0]);
    } else if (num && numbers.size() >= 2) {
        while (numbers.size() < 4)
            numbers.push_back(1);
        field->type = bc::F4;
        field->data.resize(16);
        memcpy(field->data.data(), numbers.data(), 16);
        field->count = 16;
    } else {
        field->type = bc::STRING;
        field->set_text(value);
    }
}
static void apply_env_overrides(Editor& editor) {
    bc::Node* env = env_node(editor.project);
    if (!env)
        return;
    for (auto& kv : editor.envOverrides) {
        auto eq = kv.find('=');
        if (eq != std::string::npos)
            set_field(*env, kv.substr(0, eq), kv.substr(eq + 1));
    }
}

// The day map a weather variant is made from (level_01/rain_tdm -> level_01/day_tdm).
static std::string base_of(const std::string& project) {
    auto slash = project.find('/');
    if (slash == std::string::npos)
        return project;
    std::string level = project.substr(0, slash), mapName = project.substr(slash + 1);
    auto underscore = mapName.find('_');
    if (underscore == std::string::npos)
        return project;
    std::string prefix = mapName.substr(0, underscore);
    return (prefix == "rain" || prefix == "evn") ? level + "/day_" + mapName.substr(underscore + 1) : project;
}
static size_t collision_sig(bc::Node& root) {
    std::string all;
    if (bc::Node* collisionObjects = root.get("collision_objects")) {
        auto dumped = bc::dump(*collisionObjects);
        all.append(dumped.begin(), dumped.end());
    }
    if (bc::Node* clients = root.get("client_objects"))
        for (auto& object : clients->kids)
            if (bc::Node* geometries = object.child("collision_geometries")) {
                auto dumped = bc::dump(*geometries);
                all.append(dumped.begin(), dumped.end());
            }
    return std::hash<std::string>{}(all);
}
// A changed collision needs a new map checksum.
bool collision_changed(Project& project) {
    return project.hasBase && collision_sig(project.root) != project.baseSignature;
}

XMFLOAT3 color_of_type(const std::string& type) {
    if (type == "environment_probe")
        return {0.3f, 0.7f, 1.f};
    if (type == "ambient_light" || type.find("light") != std::string::npos)
        return {1.f, 0.9f, 0.3f};
    if (type == "decal")
        return {0.8f, 0.4f, 1.f};
    if (type == "particle")
        return {1.f, 0.4f, 0.2f};
    if (type.find("sound") != std::string::npos)
        return {0.4f, 1.f, 0.6f};
    if (type == "respawn")
        return {0.2f, 1.f, 0.2f};
    if (type == "zone")
        return {1.f, 0.2f, 0.2f};
    return {0.8f, 0.8f, 0.8f};
}

void build_instance(Project& project, Vfs& vfs, Renderer& renderer, Inst& inst) {
    bc::Node* object = obj(project, inst.list, inst.index);
    XMMATRIX world = world_of(object);
    XMStoreFloat4x4(&inst.world, world);
    inst.mirrored = XMVectorGetX(XMMatrixDeterminant(world)) < 0;
    float position[3] = {0, 0, 0};
    getv(object, "position", position);
    inst.pos = {position[0], position[1], position[2]};
    inst.type = gets(object, "game_object_type");
    inst.label = gets(object, "model_name");
    if (inst.label.empty())
        inst.label = gets(object, "name");
    if (inst.type.empty())
        inst.type = inst.list == L_VISUAL      ? "mesh"
                    : inst.list == L_COLLISION ? "collision"
                    : inst.list == L_RESPAWN   ? "respawn"
                    : inst.list == L_ZONE      ? "zone"
                                               : "object";
    // Objects without a model get a small box around their position.
    inst.model = inst.list == L_VISUAL ? model(vfs, renderer, inst.label) : nullptr;
    inst.surface = inst.list == L_VISUAL ? SURFACE_STATIC : 0;  // the editor draws every model as static geometry
    XMFLOAT3 boundsMin = inst.model ? inst.model->bmin : XMFLOAT3{-0.3f, -0.3f, -0.3f},
             boundsMax = inst.model ? inst.model->bmax : XMFLOAT3{0.3f, 0.3f, 0.3f};
    if (!inst.model)
        world = XMMatrixTranslation(position[0], position[1], position[2]);
    BoundingBox box;
    BoundingBox::CreateFromPoints(box, XMLoadFloat3(&boundsMin), XMLoadFloat3(&boundsMax));
    box.Transform(box, world);
    inst.wmin = {box.Center.x - box.Extents.x, box.Center.y - box.Extents.y, box.Center.z - box.Extents.z};
    inst.wmax = {box.Center.x + box.Extents.x, box.Center.y + box.Extents.y, box.Center.z + box.Extents.z};
    inst.probe = -1;
    float best = 1e30f;  // the probe whose box is nearest (normalized distance)
    for (int probeIndex = 0; probeIndex < (int)project.probes.size(); probeIndex++) {
        auto& probe = project.probes[probeIndex];
        float score = 0;
        score = std::max(score, fabsf(position[0] - probe.pos.x) / std::max(probe.ext.x, 0.5f));
        score = std::max(score, fabsf(position[1] - probe.pos.y) / std::max(probe.ext.y, 0.5f));
        score = std::max(score, fabsf(position[2] - probe.pos.z) / std::max(probe.ext.z, 0.5f));
        if (score < best) {
            best = score;
            inst.probe = probeIndex;
        }
    }
    inst.probeScore = best;
    read_editor_fields(project, inst);
}

struct GrassDef {
    Model* model;
    float probability, scale;
};

struct GrassLayer {
    const float* positions = nullptr;
    const float* normals = nullptr;
    size_t count = 0;
    std::vector<GrassDef> defs;
    float sum = 0;
    bool randomDir = true, faceNormal = true;
    float randomScale = 0;
};

static void veg_chunks(const std::vector<uint8_t>& bytes, GrassLayer& grassLayer) {
    for (size_t at = 0; at + 8 <= bytes.size();) {
        uint32_t id, chunkSize;
        memcpy(&id, &bytes[at], 4);
        memcpy(&chunkSize, &bytes[at + 4], 4);
        chunkSize &= 0x3fffffff;
        if (at + 8 + chunkSize > bytes.size())
            break;
        if (id == 0x58) {
            grassLayer.positions = (const float*)&bytes[at + 8];
            grassLayer.count = chunkSize / 12;
        }
        if (id == 0x59 && chunkSize / 12 >= grassLayer.count)
            grassLayer.normals = (const float*)&bytes[at + 8];
        at += 8 + chunkSize;
    }
}

static void grass_defs(Vfs& vfs, Renderer& renderer, bc::Node& layer, GrassLayer& grassLayer) {
    if (bc::Node* modelDefs = layer.child("model_def"))
        for (auto& modelEntry : modelDefs->kids)
            if (Model* found = model(vfs, renderer, gets(&modelEntry, "name")); found && !found->surfaces.empty()) {
                grassLayer.defs.push_back({found, getf(&modelEntry, "probability", 1), getf(&modelEntry, "scale", 1)});
                grassLayer.sum += grassLayer.defs.back().probability;
            }
}

static void add_grass(Project& project, const GrassLayer& grassLayer, size_t sample) {
    const float* positions = grassLayer.positions;
    const float* normals = grassLayer.normals;
    const std::vector<GrassDef>& defs = grassLayer.defs;
    uint32_t seed = (uint32_t)(sample * 2654435761u) ^ ((uint32_t)project.grass.size() * 40503u + 1);
    auto nextRandom = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return (seed & 0xffffff) / 16777216.f;
    };
    float pick = nextRandom() * grassLayer.sum;
    size_t defIndex = 0;
    while (defIndex + 1 < defs.size() && pick > defs[defIndex].probability) {
        pick -= defs[defIndex].probability;
        defIndex++;
    }
    float size = defs[defIndex].scale * (1 + grassLayer.randomScale * (nextRandom() - 0.5f)),
          yaw = grassLayer.randomDir ? nextRandom() * XM_2PI : 0;
    XMVECTOR up =
        grassLayer.faceNormal && normals
            ? XMVector3Normalize(XMVectorSet(normals[sample * 3], normals[sample * 3 + 1], normals[sample * 3 + 2], 0))
            : XMVectorSet(0, 1, 0, 0);
    XMVECTOR axis = XMVector3Cross(XMVectorSet(0, 1, 0, 0), up);
    float angle = acosf(std::clamp(XMVectorGetY(up), -1.f, 1.f));
    XMMATRIX tilt = XMVectorGetX(XMVector3LengthSq(axis)) > 1e-8f
                        ? XMMatrixRotationAxis(XMVector3Normalize(axis), angle)
                        : XMMatrixIdentity();
    XMMATRIX world = XMMatrixScaling(size, size, size) * XMMatrixRotationY(yaw) * tilt *
                     XMMatrixTranslation(positions[sample * 3], positions[sample * 3 + 1], positions[sample * 3 + 2]);
    Inst inst;
    inst.list = -1;
    inst.index = (int)sample;
    inst.model = defs[defIndex].model;
    XMStoreFloat4x4(&inst.world, world);
    inst.pos = {positions[sample * 3], positions[sample * 3 + 1], positions[sample * 3 + 2]};
    BoundingBox box;
    BoundingBox::CreateFromPoints(box, XMLoadFloat3(&inst.model->bmin), XMLoadFloat3(&inst.model->bmax));
    box.Transform(box, world);
    inst.wmin = {box.Center.x - box.Extents.x, box.Center.y - box.Extents.y, box.Center.z - box.Extents.z};
    inst.wmax = {box.Center.x + box.Extents.x, box.Center.y + box.Extents.y, box.Center.z + box.Extents.z};
    float best = 1e30f;
    for (int probeIndex = 0; probeIndex < (int)project.probes.size(); probeIndex++) {
        auto& probe = project.probes[probeIndex];
        float score = std::max({fabsf(inst.pos.x - probe.pos.x) / std::max(probe.ext.x, 0.5f),
                                fabsf(inst.pos.y - probe.pos.y) / std::max(probe.ext.y, 0.5f),
                                fabsf(inst.pos.z - probe.pos.z) / std::max(probe.ext.z, 0.5f)});
        if (score < best) {
            best = score;
            inst.probe = probeIndex;
        }
    }
    project.grass.push_back(inst);
}

// One layer per .veg file (projects/<level>/<filename>): chunks 0x58 positions and 0x59 normals, 3 floats each.
// shortcut: the game's random sequence for model / yaw / scale is not reproduced (a hash of the position's index
// instead).
void load_grass(Project& project, Vfs& vfs, Renderer& renderer) {
    project.grass.clear();
    bc::Node* clients = list_node(project, L_CLIENT);
    if (!clients)
        return;
    std::string level = project.name.substr(0, project.name.find('/'));
    for (auto& object : clients->kids) {
        if (gets(&object, "game_object_type") != "vegetation")
            continue;
        bc::Node* layers = object.child("layers");
        if (!layers)
            continue;
        for (auto& layer : layers->kids) {
            if (getf(&layer, "visible", 1) <= 0)
                continue;
            std::vector<uint8_t> bytes;
            if (!vfs.read("projects/" + level + "/" + gets(&layer, "filename"), bytes))
                continue;
            GrassLayer grassLayer;
            veg_chunks(bytes, grassLayer);
            grass_defs(vfs, renderer, layer, grassLayer);
            if (!grassLayer.positions || grassLayer.defs.empty() || grassLayer.sum <= 0)
                continue;
            grassLayer.randomDir = getf(&layer, "random_dir", 1) > 0;
            grassLayer.faceNormal = getf(&layer, "use_face_normal", 1) > 0;
            grassLayer.randomScale = getf(&layer, "random_scale", 0);
            for (size_t sample = 0; sample < grassLayer.count; sample++)
                add_grass(project, grassLayer, sample);
        }
    }
}

// As the game reads it: geometry 1 = box, else a sphere of the largest extent; inner = extent - probe_side_width.
static void probe_shape(const bc::Node& object, Probe& probe) {
    XMMATRIX world = world_of(&object), worldInverse = XMMatrixInverse(nullptr, world);
    XMFLOAT4X4 inverse;
    XMStoreFloat4x4(&inverse, worldInverse);
    bool box = getf(&object, "geometry", 1) == 1;
    float side = std::max(getf(&object, "probe_side_width", 0.5f), 0.01f);
    float extent[3] = {probe.ext.x, probe.ext.y, probe.ext.z}, emax = std::max({extent[0], extent[1], extent[2]});
    for (int axis = 0; axis < 3; axis++)
        probe.toBoxSpace[axis] = {(&inverse._11)[axis], (&inverse._21)[axis], (&inverse._31)[axis],
                                  (&inverse._41)[axis]};
    float power = getf(&object, "attenuation_power", 1), directional = getf(&object, "directional_factor", 0.5f);
    if (box) {
        probe.inner = {std::max(extent[0] - side, 0.01f), std::max(extent[1] - side, 0.01f),
                       std::max(extent[2] - side, 0.01f), power};
        probe.outer = {extent[0], extent[1], extent[2], directional};
    } else {
        // inner.y = 0 marks a sphere for the shader (a box's inner.y is at least 0.01).
        probe.inner = {std::max(emax - side, 0.01f), 0, 0, power};
        probe.outer = {emax / std::max(extent[0], 1e-3f), emax / std::max(extent[1], 1e-3f),
                       emax / std::max(extent[2], 1e-3f), directional};
    }
    BoundingOrientedBox orientedBox(XMFLOAT3{0, 0, 0}, XMFLOAT3{1, 1, 1}, XMFLOAT4{0, 0, 0, 1});
    orientedBox.Transform(orientedBox, world);
    XMFLOAT3 corners[8];
    orientedBox.GetCorners(corners);
    probe.bmin = {1e9f, 1e9f, 1e9f};
    probe.bmax = {-1e9f, -1e9f, -1e9f};
    for (auto& corner : corners) {
        probe.bmin = {std::min(probe.bmin.x, corner.x), std::min(probe.bmin.y, corner.y),
                      std::min(probe.bmin.z, corner.z)};
        probe.bmax = {std::max(probe.bmax.x, corner.x), std::max(probe.bmax.y, corner.y),
                      std::max(probe.bmax.z, corner.z)};
    }
}

// 0.69 stores SH values; 0.47 only the average colours of the cube faces.
static void probe_light(const bc::Node& object, Probe& probe) {
    // The stored SH values are radiance x capture exposure (1 / (1.2 x 2^EV)): undo that.
    // shortcut: multiplier taken as the probe intensity (cb4[0].w), not confirmed against the game.
    float radianceScale = 1.2f * exp2f(getf(&object, "capture_exposure_value", 13)) * getf(&object, "multiplier", 1);
    // The reflection cube holds the same scaled light. specular_multiplier -1 (its default) means not set: then 1,
    // not confirmed against the game.
    float specular = getf(&object, "specular_multiplier", -1);
    probe.reflectScale = radianceScale * (specular >= 0 ? specular : 1);
    probe.cube = gets(&object, "texture");
    probe.parallax = getf(&object, "use_parallax_correction", 1) > 0;
    for (int coefficient = 0; coefficient < 9; coefficient++) {
        float rgb[3] = {0, 0, 0};
        getv(&object, ("sh_coefficient_" + std::to_string(coefficient)).c_str(), rgb);
        probe.sh[coefficient] = {rgb[0] * radianceScale, rgb[1] * radianceScale, rgb[2] * radianceScale, 0};
    }
    float faceColors[6][4] = {};
    if (!object.child("sh_coefficient_0") && getv(&object, "face_average_color_0", faceColors[0], 3)) {
        // 0.47: the average colour of each cube face (+x -x +y -y +z -z) -> SH bands 0-1 that give back
        // each face's colour.
        for (int face = 1; face < 6; face++)
            getv(&object, ("face_average_color_" + std::to_string(face)).c_str(), faceColors[face], 3);
        float* sh0 = &probe.sh[0].x;
        float* sh1 = &probe.sh[1].x;
        float* sh2 = &probe.sh[2].x;
        float* sh3 = &probe.sh[3].x;
        for (int channel = 0; channel < 3; channel++) {
            float avg = (faceColors[0][channel] + faceColors[1][channel] + faceColors[2][channel] +
                         faceColors[3][channel] + faceColors[4][channel] + faceColors[5][channel]) /
                        6;
            float bandFactor = 0.75f / 0.488603f;  // shIrr band-1 factor (2/3 * 0.488603)
            sh0[channel] = avg / 0.282095f;
            sh1[channel] = -(faceColors[2][channel] - faceColors[3][channel]) * 0.5f * bandFactor;
            sh2[channel] = (faceColors[4][channel] - faceColors[5][channel]) * 0.5f * bandFactor;
            sh3[channel] = -(faceColors[0][channel] - faceColors[1][channel]) * 0.5f * bandFactor;
        }
    }
}

static void collect_probes(Project& project) {
    if (bc::Node* clients = list_node(project, L_CLIENT))
        for (auto& object : clients->kids)
            if (gets(&object, "game_object_type") == "environment_probe") {
                Probe probe{};
                float position[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
                getv(&object, "position", position);
                getv(&object, "scale", scale);
                probe.pos = {position[0], position[1], position[2]};
                probe.ext = {fabsf(scale[0]), fabsf(scale[1]),
                             fabsf(scale[2])};  // scale = half extents
                probe_shape(object, probe);
                probe_light(object, probe);
                if (probe.sh[0].x + probe.sh[0].y + probe.sh[0].z > 0)
                    project.probes.push_back(probe);
            }
}

ProbeGrid probe_grid(const std::vector<Probe>& probes) {
    constexpr float kMostCells = 128;  // cells along the longer side
    constexpr float kSmallestCell = 2;  // metres
    ProbeGrid grid;
    if (probes.empty())
        return grid;
    float lowX = 1e30f, lowZ = 1e30f, highX = -1e30f, highZ = -1e30f;
    for (const Probe& probe : probes) {
        lowX = std::min(lowX, probe.bmin.x);
        lowZ = std::min(lowZ, probe.bmin.z);
        highX = std::max(highX, probe.bmax.x);
        highZ = std::max(highZ, probe.bmax.z);
    }
    float cell = std::max(std::max(highX - lowX, highZ - lowZ) / kMostCells, kSmallestCell);
    grid.cornerX = lowX;
    grid.cornerZ = lowZ;
    grid.cellsPerMetre = 1 / cell;
    grid.columns = (int)((highX - lowX) / cell) + 1;
    grid.rows = (int)((highZ - lowZ) / cell) + 1;
    std::vector<std::vector<uint32_t>> cellProbes((size_t)grid.columns * grid.rows);
    auto column_of = [&](float x) { return std::clamp((int)((x - lowX) / cell), 0, grid.columns - 1); };
    auto row_of = [&](float z) { return std::clamp((int)((z - lowZ) / cell), 0, grid.rows - 1); };
    for (uint32_t probeIndex = 0; probeIndex < (uint32_t)probes.size(); probeIndex++) {
        const Probe& probe = probes[probeIndex];
        for (int row = row_of(probe.bmin.z); row <= row_of(probe.bmax.z); row++)
            for (int column = column_of(probe.bmin.x); column <= column_of(probe.bmax.x); column++)
                cellProbes[(size_t)row * grid.columns + column].push_back(probeIndex);
    }
    for (const std::vector<uint32_t>& inCell : cellProbes) {
        grid.cells.push_back((uint32_t)grid.list.size());
        grid.cells.push_back((uint32_t)inCell.size());
        grid.list.insert(grid.list.end(), inCell.begin(), inCell.end());
    }
    return grid;
}

// An immutable structured buffer of count items and its view (both null when count is 0).
static void structured_buffer(const Renderer& renderer, const void* items, size_t count, UINT stride,
                              ID3D11Buffer*& buffer, ID3D11ShaderResourceView*& view) {
    if (!count)
        return;
    D3D11_BUFFER_DESC bufferDesc{(UINT)(count * stride), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0,
                                 D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
    D3D11_SUBRESOURCE_DATA data{items};
    renderer.dev->CreateBuffer(&bufferDesc, &data, &buffer);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_UNKNOWN;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srvDesc.Buffer.NumElements = (UINT)count;
    if (buffer)
        renderer.dev->CreateShaderResourceView(buffer, &srvDesc, &view);
}

// For the game lighting shader: the probe grid (t23, t24).
static void upload_probe_grid(const Project& project, Renderer& renderer) {
    release(renderer.probeCellSrv);
    release(renderer.probeCellBuf);
    release(renderer.probeListSrv);
    release(renderer.probeListBuf);
    ProbeGrid grid = probe_grid(project.probes);
    renderer.probeGrid = {grid.cornerX, grid.cornerZ, grid.cellsPerMetre, 0};
    renderer.probeGridSize[0] = grid.columns;
    renderer.probeGridSize[1] = grid.rows;
    structured_buffer(renderer, grid.cells.data(), grid.cells.size() / 2, 2 * sizeof(uint32_t), renderer.probeCellBuf,
                      renderer.probeCellSrv);
    structured_buffer(renderer, grid.list.data(), grid.list.size(), sizeof(uint32_t), renderer.probeListBuf,
                      renderer.probeListSrv);
}

// For the game lighting shader: gProbes (t8), their reflection cubes (t18) and the probe grid.
static void upload_probes(const Project& project, Vfs& vfs, Renderer& renderer) {
    release(renderer.probeSrv);
    release(renderer.probeBuf);
    upload_probe_grid(project, renderer);
    if (project.probes.empty())
        return;
    // One cube array, read again only when the names change.
    std::vector<std::string> cubeNames;
    for (const Probe& probe : project.probes)
        cubeNames.push_back(probe.cube);
    update_probe_cubes(vfs, renderer, cubeNames, renderer.probeCubes);
    struct GpuProbe {
        XMFLOAT4 c0, c1, c2, inner, outer, sh[9], center, reflect;
    };
    std::vector<GpuProbe> gpuProbes;
    for (size_t index = 0; index < project.probes.size(); index++) {
        const Probe& probe = project.probes[index];
        GpuProbe gpuProbe{probe.toBoxSpace[0], probe.toBoxSpace[1], probe.toBoxSpace[2], probe.inner, probe.outer};
        for (int coefficient = 0; coefficient < 9; coefficient++)
            gpuProbe.sh[coefficient] = probe.sh[coefficient];
        gpuProbe.center = {probe.pos.x, probe.pos.y, probe.pos.z, (float)renderer.probeCubes.slices[index]};
        gpuProbe.reflect = {probe.parallax ? 1.f : 0.f, probe.reflectScale, (float)renderer.probeCubes.mips - 1, 0};
        gpuProbes.push_back(gpuProbe);
    }
    structured_buffer(renderer, gpuProbes.data(), gpuProbes.size(), sizeof(GpuProbe), renderer.probeBuf,
                      renderer.probeSrv);
}

static void map_bounds(Project& project) {
    XMFLOAT3 boundsMin{1e9f, 1e9f, 1e9f}, boundsMax{-1e9f, -1e9f, -1e9f};
    for (auto& inst : project.inst)
        if (inst.list == L_VISUAL) {
            boundsMin = {std::min(boundsMin.x, inst.wmin.x), std::min(boundsMin.y, inst.wmin.y),
                         std::min(boundsMin.z, inst.wmin.z)};
            boundsMax = {std::max(boundsMax.x, inst.wmax.x), std::max(boundsMax.y, inst.wmax.y),
                         std::max(boundsMax.z, inst.wmax.z)};
        }
    project.bmin = boundsMin;
    project.bmax = boundsMax;
}

void rebuild(Editor& editor, Renderer& renderer) {
    editor.project.inst.clear();
    editor.project.probes.clear();
    collect_probes(editor.project);
    for (int listIndex = 0; listIndex < L_COUNT; listIndex++) {
        editor.project.instStart[listIndex] = (int)editor.project.inst.size();
        if (bc::Node* listNode = list_node(editor.project, listIndex))
            for (int index = 0; index < (int)listNode->kids.size(); index++) {
                Inst inst;
                inst.list = listIndex;
                inst.index = index;
                build_instance(editor.project, editor.vfs, renderer, inst);
                editor.project.inst.push_back(inst);
            }
    }
    load_grass(editor.project, editor.vfs, renderer);
    upload_probes(editor.project, editor.vfs, renderer);
    map_bounds(editor.project);
    editor.project.instRevision++;
    if (editor.sel.valid() && !obj(editor.project, editor.sel.list, editor.sel.index))
        editor.sel = {};
    editor.selSet.erase(std::remove_if(editor.selSet.begin(), editor.selSet.end(),
                                       [&editor](const Sel& selection) {
                                           return !obj(editor.project, selection.list, selection.index);
                                       }),
                        editor.selSet.end());
    sel_changed(editor);
    sync_sel(editor);
    check_isolation(editor);
    renderer.shadowDirty = true;
}
// Where rebuild put it, else searched (a list grew since).
Inst* inst_of(Project& project, int list, int index) {
    if (list >= 0 && list < L_COUNT && index >= 0) {
        size_t guess = (size_t)project.instStart[list] + (size_t)index;
        if (guess < project.inst.size() && project.inst[guess].list == list && project.inst[guess].index == index)
            return &project.inst[guess];
    }
    for (auto& inst : project.inst)
        if (inst.list == list && inst.index == index)
            return &inst;
    return nullptr;
}
void refresh(Project& project, Vfs& vfs, Renderer& renderer, int list, int index) {
    if (Inst* inst = inst_of(project, list, index))
        build_instance(project, vfs, renderer, *inst);
    renderer.shadowDirty = true;
}

bool open_project(Editor& editor, Renderer& renderer, const std::string& name) {
    std::vector<uint8_t> bytes;
    if (!editor.vfs.read("projects/" + name + "/client_project", bytes)) {
        report_error(editor.log, "Cannot open " + name + ": the game folder has no such map");
        return false;
    }
    try {
        editor.project.root = bc::load(bytes);
    } catch (std::exception& error) {
        report_error(editor.log, "Cannot open " + name + ": " + error.what());
        return false;
    }
    editor.project.name = name;
    editor.project.loaded = true;
    editor.project.dirty = false;
    editor.project.history = {};
    editor.sel = {};
    editor.view.isolating = false;
    editor.openGroup.clear();
    std::vector<uint8_t> baseBytes;
    editor.project.hasBase = false;
    if (editor.vfs.read("projects/" + base_of(name) + "/client_project", baseBytes, false)) {
        try {
            bc::Node baseRoot = bc::load(baseBytes);
            editor.project.baseSignature = collision_sig(baseRoot);
            editor.project.hasBase = true;
        } catch (...) {
        }
    }
    apply_env_overrides(editor);
    rebuild(editor, renderer);
    editor.project.history.savedTree = editor.project.root;
    float cameraPos[3], cameraDir[3];  // the map author's last editor camera
    if (getv(editor.project.root.child("camera"), "position", cameraPos) &&
        getv(editor.project.root.child("camera"), "direction", cameraDir)) {
        renderer.cam.pos = {cameraPos[0], cameraPos[1], cameraPos[2]};
        renderer.cam.yaw = atan2f(cameraDir[0], cameraDir[2]);
        renderer.cam.pitch = asinf(std::clamp(cameraDir[1], -1.f, 1.f));
    } else {
        renderer.cam.pos = {(editor.project.bmin.x + editor.project.bmax.x) / 2, 60,
                            (editor.project.bmin.z + editor.project.bmax.z) / 2 - 60};
        renderer.cam.yaw = 0;
        renderer.cam.pitch = -0.5f;
    }
    editor.log.status = "opened " + name +
                        (fs::exists(editor.settings.overlay / "projects" / fs::u8path(name) / "client_project")
                             ? " (edited copy from overlay)"
                             : "");
    std::string prefabReport = prefab_link_report(editor);
    if (!prefabReport.empty()) {
        editor.log.status = prefabReport;
        logln(editor.log, prefabReport);
    }
    return true;
}

bool save_project(Editor& editor) {
    if (!editor.project.loaded)
        return false;
    try {
        bc::sync_env_keyframes(editor.project.root);  // the game plays the key frames
        int groundFiles = terr_save(editor.settings, editor.vfs, editor.terrain, editor.project);
        if (groundFiles)
            logln(editor.log, "ground: " + std::to_string(groundFiles) + " model files written");
        auto data = bc::dump(editor.project.root);
        bc::load(data);  // must parse back
        fs::path out = editor.settings.overlay / "projects" / fs::u8path(editor.project.name) / "client_project";
        fs::create_directories(out.parent_path());
        FILE* file = _wfopen(out.c_str(), L"wb");
        if (!file) {
            report_error(editor.log,
                         "Cannot save " + editor.project.name + ": " + out.u8string() + " cannot be written");
            return false;
        }
        fwrite(data.data(), 1, data.size(), file);
        fclose(file);
        editor.project.dirty = false;
        editor.project.history.savedAt = editor.project.history.done;
        editor.project.history.savedTree = editor.project.root;
        editor.log.status = "Saved " + editor.project.name;
        logln(editor.log, "saved " + out.u8string());
        return true;
    } catch (std::exception& error) {
        report_error(editor.log, "Cannot save " + editor.project.name + ": " + error.what());
        return false;
    }
}
static bool names_it(const bc::Node& node, const std::string& name) {
    if (node.kind() == bc::STRING && node.data.size() == name.size() + 1 && node.text() == name)
        return true;
    for (const bc::Node& kid : node.kids)
        if (names_it(kid, name))
            return true;
    return false;
}
std::vector<Sel> objects_naming(const Project& project, const std::string& name) {
    std::vector<Sel> uses;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(project, list))
            for (int index = 0; index < (int)objects->kids.size(); index++)
                if (names_it(objects->kids[index], name))
                    uses.push_back({list, index});
    return uses;
}
