#include "browser/model_info.h"
#include "render/models.h"

// A collision face name without a game material: its surface type is the name without the exporter's prefix.
static std::string face_type(const std::string& faceName) {
    return faceName.rfind("coll_", 0) == 0 ? faceName.substr(5) : faceName;
}

// The settings file now, the rest in model_info_step.
void model_info_start(ModelInfo& info, const Vfs& vfs, const std::string& name) {
    info = ModelInfo{};
    info.name = name;
    std::vector<uint8_t> bytes;
    if (!vfs.read("models/" + name + ".model/settings", bytes))
        return;
    try {
        bc::Node settings = bc::load(bytes);
        for (std::vector<std::string>& surfaces : lod_lists(settings))
            info.lods.push_back({std::move(surfaces), 0});
        for (const ModelLod& lod : info.lods)
            for (const std::string& surface : lod.surfaces)
                if (const bc::Node* material = settings.get("material_settings." + surface + ".material_name"))
                    if (std::find(info.materials.begin(), info.materials.end(), material->text()) ==
                        info.materials.end())
                        info.materials.push_back(material->text());
        if (const bc::Node* gameMaterials = settings.child("game_material_settings"))
            for (const bc::Node& entry : gameMaterials->kids)
                if (const bc::Node* gameMaterial = entry.child("game_material_name"))
                    info.faceMaterials[entry.name] = gameMaterial->text();
    } catch (...) {
    }
}

static void read_collision(ModelInfo& info, const Vfs& vfs) {
    std::string base = "models/" + info.name + ".model/collision/";
    std::vector<uint8_t> vertices, indices, faces;
    if (!vfs.read(base + "vertices", vertices) || !vfs.read(base + "indices", indices))
        return;
    vfs.read(base + "face_data", faces);
    if (!parse_collision(vertices, indices, faces, info.collision))
        return;
    for (const std::string& faceName : info.collision.faceNames) {
        auto material = info.faceMaterials.find(faceName);
        bool named = material != info.faceMaterials.end() && !material->second.empty();
        info.faceTypes.push_back(named ? material->second : face_type(faceName));
    }
    if (info.faceTypes.empty())
        info.faceTypes.push_back("(no surface type)");
    for (uint16_t face : info.collision.faces)
        info.typeTriangles[info.faceTypes[face]]++;
}

// 0 when the export properties are missing or unreadable.
static int surface_triangles(const Vfs& vfs, const std::string& model, const std::string& surface) {
    std::vector<uint8_t> bytes;
    try {
        if (vfs.read("models/" + model + ".model/render/" + surface + "/export_properties", bytes))
            if (const bc::Node* primitives = bc::load(bytes).get("source.primitives"))
                return primitives->as_int();
    } catch (...) {
    }
    return 0;
}
// Null past the last LOD's surfaces.
static ModelLod* lod_of_step(ModelInfo& info, size_t step, size_t& surface) {
    for (ModelLod& lod : info.lods) {
        if (step < lod.surfaces.size()) {
            surface = step;
            return &lod;
        }
        step -= lod.surfaces.size();
    }
    return nullptr;
}
// A surface's triangles per step, then the collision; true when all is read.
bool model_info_step(ModelInfo& info, const Vfs& vfs, Deadline deadline) {
    while (!info.done && !past(deadline)) {
        size_t surface = 0;
        if (ModelLod* lod = lod_of_step(info, info.nextStep++, surface))
            lod->triangles += surface_triangles(vfs, info.name, lod->surfaces[surface]);
        else {
            read_collision(info, vfs);
            info.done = true;
        }
    }
    return info.done;
}

// All mip levels: a third more than the largest. DXT1 half a byte per pixel, the other block formats one, else four.
uint64_t texture_memory(int width, int height, const std::string& format) {
    uint64_t pixels = (uint64_t)std::max(width, 0) * (uint64_t)std::max(height, 0);
    uint64_t largest = format == "DXT1"                                                               ? pixels / 2
                       : format == "DXT3" || format == "DXT5" || format == "ATI2" || format == "BC5U" ? pixels
                                                                                                      : pixels * 4;
    return largest * 4 / 3;
}

std::string memory_text(uint64_t bytes) {
    char text[32];
    if (bytes >= 1024 * 1024)
        snprintf(text, sizeof text, "%.1f MB", bytes / 1048576.0);
    else
        snprintf(text, sizeof text, "%.0f KB", std::ceil(bytes / 1024.0));
    return text;
}

// RGBA8, opaque: a hue from the name, so a type keeps its colour in every model.
uint32_t surface_colour(const std::string& surfaceType) {
    uint32_t hash = 2166136261u;
    for (char letter : surfaceType)
        hash = (hash ^ (uint8_t)letter) * 16777619u;
    float hue = (hash % 360) / 60.f;
    float rising = hue - floorf(hue);
    float channels[6][3] = {{1, rising, 0},     {1 - rising, 1, 0}, {0, 1, rising},
                            {0, 1 - rising, 1}, {rising, 0, 1},     {1, 0, 1 - rising}};
    const float* rgb = channels[(int)hue % 6];
    auto toByte = [](float value) {
        return (uint32_t)(70 + value * 185);
    };  // light colours: never black
    return toByte(rgb[0]) | toByte(rgb[1]) << 8 | toByte(rgb[2]) << 16 | 0xFF000000u;
}
