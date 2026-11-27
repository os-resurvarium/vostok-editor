// Axes and offset as in the scene import (glTF frame), so ground and buildings line up: columns along +x, rows +z.
// shortcut: one detail level per tile and baked textures instead of the game's vertex-blend terrain material
// (vertex_blend_technique); good to a few hundred metres of map, revisit for big maps or close-up ground detail.
#include "tools/terrain_import.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/scene.h"
#include "tools/edit_tools.h"
#include "tools/scene_import.h"
#include "tools/terrain_paint.h"
#include "tools/terrain_sculpt.h"

// "game:" paths name a game texture and stay as they are.
static std::string terrain_path(const fs::path& dir, const JVal& value) {
    return value.text.empty()                  ? std::string()
           : value.text.rfind("game:", 0) == 0 ? value.text
                                               : (dir / fs::u8path(value.text)).u8string();
}

static bool terrain_band(const JVal& value, float out[3]) {
    if (value.items.size() >= 2) {
        out[0] = (float)value[(size_t)0].as_double();
        out[1] = (float)value[(size_t)1].as_double();
        out[2] = (float)value[(size_t)2].as_double(0);
        return true;
    }
    return false;
}

static void terrain_spec_look(const JVal& root, TerrainSpec& spec) {
    const JVal& erosion = root["erosion"];
    spec.look.droplets = erosion["droplets"].as_int(0);
    spec.look.seed = erosion["seed"].as_int(1);
    if (root["triplanar"].type == JVal::BOOL)
        spec.look.triplanar = root["triplanar"].number != 0;
    if (root["stochastic"].type == JVal::BOOL)
        spec.look.stochastic = root["stochastic"].number != 0;
    spec.look.heightBlend = (float)root["height_blend"].as_double(spec.look.heightBlend);
    spec.look.macro = (float)root["macro_variation"].as_double(spec.look.macro);
    spec.look.cavity = (float)root["cavity_darkening"].as_double(spec.look.cavity);
}

static void terrain_spec_grid(const JVal& root, const fs::path& dir, TerrainSpec& spec) {
    spec.heightmap = terrain_path(dir, root["heightmap"]);
    spec.columns = root["columns"].as_int(0);
    spec.rows = root["rows"].as_int(0);
    spec.bigEndian = root["big_endian"].type == JVal::BOOL && root["big_endian"].number != 0;
    spec.flipRows = root["flip_rows"].type == JVal::BOOL && root["flip_rows"].number != 0;
    // Transpose: the picture's columns run along z, its rows along x.
    spec.transpose = root["transpose"].type == JVal::BOOL && root["transpose"].number != 0;
    for (int index = 0; index < 2; index++) {
        spec.size[index] = (float)root["size"][(size_t)index].as_double(spec.size[index]);
        spec.height[index] = (float)root["height"][(size_t)index].as_double(spec.height[index]);
    }
    for (int index = 0; index < 3; index++)
        spec.origin[index] = (float)root["origin"][(size_t)index].as_double(0);
    spec.tile = (float)root["tile"].as_double(spec.tile);
    spec.spacing = (float)root["spacing"].as_double(spec.spacing);
    spec.texels = root["texels"].as_int(spec.texels);
    spec.texelsFar = root["texels_far"].as_int(0);
    spec.spacingFar = (float)root["spacing_far"].as_double(0);
    spec.normalTexels = root["normal_texels"].as_int(0);
    spec.layered = root["material"].text == "layered";
    spec.maskTexels = root["mask_texels"].as_int(256);
    if (root["detail"].type == JVal::OBJ) {
        const JVal& detail = root["detail"];
        spec.detailAlbedo = detail["albedo"].text;
        spec.detailNormal = detail["normal"].text;
        spec.detailRepeat = (float)detail["repeat"].as_double(spec.detailRepeat);
        spec.detailNormalRepeat = (float)detail["normal_repeat"].as_double(spec.detailNormalRepeat);
        spec.detailLerp = (float)detail["lerp"].as_double(spec.detailLerp);
        spec.detailNormalScale = (float)detail["normal_scale"].as_double(spec.detailNormalScale);
    }
    for (int index = 0; index < 4; index++)
        spec.nearArea[index] = (float)root["near"][(size_t)index].as_double(0);
    for (int index = 0; index < 4; index++)
        spec.region[index] = (float)root["region"][(size_t)index].as_double(0);
    spec.collisionFar = !(root["collision_far"].type == JVal::BOOL && root["collision_far"].number == 0);
}

static TerrainLayer terrain_spec_layer(const JVal& entry, const fs::path& dir, size_t layerCount) {
    TerrainLayer layer;
    layer.name = entry["name"].text.empty() ? "layer_" + std::to_string(layerCount) : entry["name"].text;
    layer.albedo = terrain_path(dir, entry["albedo"]);
    layer.normal = terrain_path(dir, entry["normal"]);
    layer.weights = terrain_path(dir, entry["weights"]);
    layer.channel = entry["channel"].as_int(0);
    layer.tile = (float)entry["tile"].as_double(4);
    if (!entry["surface"].text.empty())
        layer.surface = entry["surface"].text;
    layer.heightTexture = terrain_path(dir, entry["height_texture"]);
    layer.slot = entry["slot"].text.empty() ? layer.name : entry["slot"].text;
    layer.fallback = entry["fallback"].text;
    for (int channel = 0; channel < 3; channel++)
        layer.tint[2 - channel] =
            (float)entry["tint"][(size_t)channel].as_double(1);  // [r, g, b] onto the b g r texels
    const JVal& rules = entry["rules"];
    if (rules.type == JVal::OBJ) {
        TerrainRule& rule = layer.rule;
        rule.on = true;
        terrain_band(rules["height"], rule.height);
        terrain_band(rules["slope"], rule.slope);
        terrain_band(rules["convex"], rule.convex);
        terrain_band(rules["flow"], rule.flow);
        terrain_band(rules["sediment"], rule.sediment);
        rule.noiseScale = (float)rules["noise_scale"].as_double(rule.noiseScale);
        rule.noiseAmount = (float)rules["noise"].as_double(rule.noiseAmount);
        rule.strength = (float)rules["strength"].as_double(1);
    }
    if (rules.type != JVal::OBJ)
        layer.rule.strength = (float)entry["strength"].as_double(1);  // a weight map's weight x strength
    return layer;
}

struct TerrainPreset {
    const char *name, *albedo, *normal, *surface;
    float tile, slope[3], convex[3], flow[3], noise, scale, strength;
};

static const TerrainPreset kTerrainPresets[] = {
    {"grass",
     "grass_01/grass_01_a",
     "grass_01/grass_01_nmap",
     "grass",
     4,
     {0, 26, 7},
     {-1e9f, 1e9f, 0},
     {0, 1, 0},
     0.35f,
     35,
     1},
    {"rocky",
     "ground_rocky_01_vc/ground_rocky_01_vc_a",
     "ground_rocky_01_vc/ground_rocky_01_vc_nmap",
     "gravel",
     4,
     {20, 40, 6},
     {0.1f, 99, 0.3f},
     {0, 1, 0},
     0.4f,
     25,
     0.9f},
    {"cliff",
     "rocky_cliff_vc/rocky_cliff_vc_a",
     "rocky_cliff_vc/rocky_cliff_vc_nmap",
     "stone",
     8,
     {36, 90, 5},
     {-1e9f, 1e9f, 0},
     {0, 1, 0},
     0.3f,
     20,
     1},
    {"riverbed",
     "ground_sand_02_vc/ground_sand_02_vc_a",
     "ground_sand_02_vc/ground_sand_02_vc_nmap",
     "sand",
     4,
     {0, 30, 5},
     {-1e9f, 1e9f, 0},
     {0.62f, 1, 0.08f},
     0.25f,
     15,
     1.2f},
    {"bog",
     "bog_n_01_vc/bog_n_01",
     "bog_n_01_vc/bog_n_01_nmap",
     "ground",
     5,
     {0, 12, 4},
     {-99, -0.3f, 0.2f},
     {0.45f, 1, 0.1f},
     0.5f,
     30,
     1.1f},
};

static void terrain_preset_layers(TerrainSpec& spec) {
    const std::string photo = "game:terrain/pve_photogrammetry_textures/";
    for (const TerrainPreset& preset : kTerrainPresets) {
        TerrainLayer layer;
        layer.name = preset.name;
        layer.surface = preset.surface;
        layer.tile = preset.tile;
        layer.albedo = photo + preset.albedo;
        layer.normal = photo + preset.normal;
        TerrainRule& rule = layer.rule;
        rule.on = true;
        rule.noiseAmount = preset.noise;
        rule.noiseScale = preset.scale;
        rule.strength = preset.strength;
        std::copy(preset.slope, preset.slope + 3, rule.slope);
        std::copy(preset.convex, preset.convex + 3, rule.convex);
        std::copy(preset.flow, preset.flow + 3, rule.flow);
        spec.layers.insert(spec.layers.begin() + (&preset - kTerrainPresets), layer);
    }
}

bool terrain_spec(const fs::path& file, TerrainSpec& spec, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!file_bytes(file, bytes)) {
        err = "cannot open " + file.u8string();
        return false;
    }
    std::string json(bytes.begin(), bytes.end());
    const char* at = json.c_str();
    JVal root;
    if (!json_parse(at, at + json.size(), root) || root.type != JVal::OBJ) {
        err = "the terrain description is not JSON";
        return false;
    }
    fs::path dir = file.parent_path();
    terrain_spec_look(root, spec);
    terrain_spec_grid(root, dir, spec);
    for (auto& entry : root["layers"].items)
        spec.layers.push_back(terrain_spec_layer(entry, dir, spec.layers.size()));

    bool usePreset = root["preset"].text == "natural";
    if (spec.layers.empty() || usePreset) {
        terrain_preset_layers(spec);
        if (root["erosion"].type != JVal::OBJ)
            spec.look.droplets = -1;  // -1: one droplet per two samples, once the size is known
    }

    if (spec.heightmap.empty()) {
        err = "the description names no heightmap";
        return false;
    }
    if (spec.size[0] <= 0 || spec.size[1] <= 0) {
        err = "size must be positive (metres)";
        return false;
    }
    return true;
}

// heights: metres, row-major, columns along x.
bool terrain_heights(TerrainSpec& spec, std::vector<float>& heights, std::string& err) {
    std::vector<uint8_t> bytes;
    if (!file_bytes(fs::u8path(spec.heightmap), bytes)) {
        err = "cannot open the heightmap " + spec.heightmap;
        return false;
    }
    std::string ext = fs::u8path(spec.heightmap).extension().u8string();
    for (auto& character : ext)
        character = (char)tolower((unsigned char)character);
    std::vector<uint16_t> samples;
    if (ext == ".raw" || ext == ".r16") {
        // Without columns and rows a RAW map is taken as square.
        size_t count = bytes.size() / 2;
        if (!spec.columns || !spec.rows) {
            int side = (int)llround(sqrt((double)count));
            spec.columns = spec.rows = side;
        }
        if ((size_t)spec.columns * spec.rows != count) {
            err = "the RAW heightmap does not hold columns x rows 16-bit samples";
            return false;
        }
        samples.resize(count);
        for (size_t index = 0; index < count; index++)
            samples[index] = spec.bigEndian ? (uint16_t)(bytes[2 * index] << 8 | bytes[2 * index + 1])
                                            : (uint16_t)(bytes[2 * index] | bytes[2 * index + 1] << 8);
    } else {
        static IWICImagingFactory* factory = nullptr;
        if (!factory) {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
                err = "Windows imaging is not available";
                return false;
            }
        }
        IWICStream* stream = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;
        bool ok = false;
        if (SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(bytes.data(), (DWORD)bytes.size())) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat16bppGray, WICBitmapDitherTypeNone, nullptr, 0,
                                            WICBitmapPaletteTypeCustom))) {
            UINT width = 0, height = 0;
            converter->GetSize(&width, &height);
            if (width && height && width <= 16385 && height <= 16385) {
                samples.resize((size_t)width * height);
                spec.columns = (int)width;
                spec.rows = (int)height;
                ok = SUCCEEDED(
                    converter->CopyPixels(nullptr, width * 2, (UINT)(samples.size() * 2), (BYTE*)samples.data()));
            }
        }
        if (converter)
            converter->Release();
        if (frame)
            frame->Release();
        if (decoder)
            decoder->Release();
        if (stream)
            stream->Release();
        if (!ok) {
            err = "cannot read the heightmap picture (16-bit PNG / TIFF, or RAW)";
            return false;
        }
    }
    if (spec.columns < 2 || spec.rows < 2) {
        err = "the heightmap is too small";
        return false;
    }

    heights.resize(samples.size());
    int pictureColumns = spec.columns;
    if (spec.transpose)
        std::swap(spec.columns, spec.rows);  // from here on: columns along x, rows along z
    for (int row = 0; row < spec.rows; row++)
        for (int column = 0; column < spec.columns; column++) {
            int from = spec.flipRows ? spec.rows - 1 - row : row;
            size_t sample =
                spec.transpose ? (size_t)column * pictureColumns + from : (size_t)from * pictureColumns + column;
            heights[(size_t)row * spec.columns + column] =
                spec.height[0] + (spec.height[1] - spec.height[0]) * samples[sample] / 65535.f;
        }
    return true;
}

// posX, posZ: metres from the origin.
static float terrain_height_at(const TerrainSpec& spec, const std::vector<float>& heights, float posX, float posZ) {
    float gridX = std::clamp(posX / spec.size[0], 0.f, 1.f) * (spec.columns - 1);
    float gridZ = std::clamp(posZ / spec.size[1], 0.f, 1.f) * (spec.rows - 1);
    int x0 = std::min((int)gridX, spec.columns - 2), z0 = std::min((int)gridZ, spec.rows - 2);
    float fracX = gridX - x0;
    float fracZ = gridZ - z0;
    const float* row0 = &heights[(size_t)z0 * spec.columns + x0];
    const float* row1 = row0 + spec.columns;
    return (row0[0] * (1 - fracX) + row0[1] * fracX) * (1 - fracZ) + (row1[0] * (1 - fracX) + row1[1] * fracX) * fracZ;
}

// channel: 0 b, 1 g, 2 r, 3 a.
float terrain_sample(const Img& image, float texU, float texV, int channel, bool wrap) {
    if (image.width == 0)
        return 0;
    float pixelX = texU * image.width - 0.5f;
    float pixelY = texV * image.height - 0.5f;
    int baseX = (int)floorf(pixelX), baseY = (int)floorf(pixelY);
    float fracX = pixelX - baseX;
    float fracY = pixelY - baseY;
    auto at = [&](int px, int py) {
        if (wrap) {
            px = ((px % image.width) + image.width) % image.width;
            py = ((py % image.height) + image.height) % image.height;
        } else {
            px = std::clamp(px, 0, image.width - 1);
            py = std::clamp(py, 0, image.height - 1);
        }
        return image.pixels[((size_t)py * image.width + px) * 4 + channel] / 255.f;
    };
    return (at(baseX, baseY) * (1 - fracX) + at(baseX + 1, baseY) * fracX) * (1 - fracY) +
           (at(baseX, baseY + 1) * (1 - fracX) + at(baseX + 1, baseY + 1) * fracX) * fracY;
}

static std::vector<uint8_t> terrain_tga(const Img& image) {
    std::vector<uint8_t> tga(18 + image.pixels.size(), 0);
    tga[2] = 2;
    tga[12] = image.width & 255;
    tga[13] = (uint8_t)(image.width >> 8);
    tga[14] = image.height & 255;
    tga[15] = (uint8_t)(image.height >> 8);
    tga[16] = 32;
    tga[17] = 0x28;
    memcpy(&tga[18], image.pixels.data(), image.pixels.size());
    return tga;
}

struct TerrainSource {
    TerrainSpec spec;
    std::vector<float> heights;
    std::vector<Img> albedo, normal, weights, relief;  // per layer
    std::vector<std::array<float, 3>> meanAlbedo, meanNormal;
    bool anyNormal = false, anyRule = false;
    float cellX = 0, cellZ = 0;  // metres between height samples
    TerrainFields fields;
};

// x0, z0: the corner in terrain metres.
struct TerrainTile {
    int column = 0, row = 0;
    float x0 = 0, z0 = 0, width = 0, depth = 0;
    bool farTile = false;
    int texels = 0;
};

struct TerrainPoint {
    float pointX, pointZ, terrainU, terrainV, pointY, slope, convex, flow, sediment;
};

static bool terrain_load_picture(Vfs& vfs, const ImpScene& layerImages, const std::string& source, Img& image,
                                 int largest) {
    if (source.rfind("game:", 0) != 0)
        return img_load(layerImages, source, image, largest);
    if (!paint_game_texture(vfs, source.substr(5), image))
        return false;
    int width = 4, height = 4;
    while (width * 2 <= std::min(image.width, largest))
        width *= 2;
    while (height * 2 <= std::min(image.height, largest))
        height *= 2;
    img_resize(image, width, height);
    return true;
}

static void terrain_load_layers(Vfs& vfs, TerrainSource& source, std::string& report) {
    const TerrainSpec& spec = source.spec;
    ImpScene layerImages;
    size_t count = spec.layers.size();
    source.albedo.resize(count);
    source.normal.resize(count);
    source.weights.resize(count);
    source.relief.resize(count);
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        const TerrainLayer& layer = spec.layers[layerIndex];
        if (!layer.albedo.empty() &&
            !terrain_load_picture(vfs, layerImages, layer.albedo, source.albedo[layerIndex], 1024))
            report += "  layer " + layer.name + ": texture not readable\n";
        if (!layer.normal.empty() &&
            !terrain_load_picture(vfs, layerImages, layer.normal, source.normal[layerIndex], 1024))
            report += "  layer " + layer.name + ": normal map not readable\n";
        if (!layer.weights.empty() &&
            !terrain_load_picture(vfs, layerImages, layer.weights, source.weights[layerIndex], 4096))
            report += "  layer " + layer.name + ": weight map not readable\n";
    }
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++)
        if (!spec.layers[layerIndex].heightTexture.empty())
            terrain_load_picture(vfs, layerImages, spec.layers[layerIndex].heightTexture, source.relief[layerIndex],
                                 512);
    source.anyNormal =
        std::any_of(source.normal.begin(), source.normal.end(), [](const Img& image) { return image.width > 0; });
    source.meanAlbedo.resize(count);
    source.meanNormal.resize(count);
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        paint_mean(source.albedo[layerIndex], source.meanAlbedo[layerIndex].data());
        paint_mean(source.normal[layerIndex], source.meanNormal[layerIndex].data());
    }
}

// Erosion first: it moves the ground the fields are computed from.
static void terrain_prepare_ground(TerrainSource& source) {
    TerrainSpec& spec = source.spec;
    source.cellX = spec.size[0] / (spec.columns - 1);
    source.cellZ = spec.size[1] / (spec.rows - 1);
    if (spec.look.droplets < 0)
        spec.look.droplets = spec.columns * spec.rows / 2;
    if (spec.look.droplets > 0)
        paint_erode(source.heights, spec.columns, spec.rows, (source.cellX + source.cellZ) / 2, spec.look.droplets,
                    spec.look.seed, source.fields.sediment);
    paint_fields(source.heights, spec.columns, spec.rows, source.cellX, source.cellZ, source.fields);
    source.anyRule =
        std::any_of(spec.layers.begin(), spec.layers.end(), [](const TerrainLayer& layer) { return layer.rule.on; });
}

// terrainU, terrainV: 0..1 over the whole terrain. Without a weight map the first layer covers everything.
static float terrain_weight_at(const TerrainSource& source, size_t layerIndex, float terrainU, float terrainV) {
    const TerrainSpec& spec = source.spec;
    const Img& weights = source.weights[layerIndex];
    if (weights.width == 0)
        return layerIndex == 0 ? 1.f : 0.f;
    float along = spec.flipRows ? 1 - terrainV : terrainV;
    int channel = std::array<int, 4>{2, 1, 0, 3}[std::clamp(spec.layers[layerIndex].channel, 0, 3)];
    return spec.transpose ? terrain_sample(weights, along, terrainU, channel, false)
                          : terrain_sample(weights, terrainU, along, channel, false);
}

static TerrainPoint terrain_point(const TerrainSource& source, float pointX, float pointZ) {
    const TerrainSpec& spec = source.spec;
    const TerrainFields& fields = source.fields;
    TerrainPoint point;
    point.pointX = pointX;
    point.pointZ = pointZ;
    point.terrainU = pointX / spec.size[0];
    point.terrainV = pointZ / spec.size[1];
    float gridX = point.terrainU * (spec.columns - 1), gridZ = point.terrainV * (spec.rows - 1);
    point.pointY = terrain_height_at(spec, source.heights, pointX, pointZ);
    point.slope = paint_field_at(fields.slope, spec.columns, spec.rows, gridX, gridZ);
    point.convex = paint_field_at(fields.convex, spec.columns, spec.rows, gridX, gridZ);
    point.flow = paint_field_at(fields.flow, spec.columns, spec.rows, gridX, gridZ);
    point.sediment = paint_field_at(fields.sediment, spec.columns, spec.rows, gridX, gridZ);
    return point;
}

static float terrain_layer_weight(const TerrainSource& source, size_t layerIndex, const TerrainPoint& point) {
    const TerrainLayer& layer = source.spec.layers[layerIndex];
    return layer.rule.on ? paint_rule_weight(layer.rule, (int)layerIndex, point.pointX, point.pointZ,
                                             point.pointY + source.spec.origin[1], point.slope, point.convex,
                                             point.flow, point.sediment)
                         : terrain_weight_at(source, layerIndex, point.terrainU, point.terrainV) * layer.rule.strength;
}

static void terrain_normal_at(const TerrainSource& source, float pointX, float pointZ, float step, float normal[3]) {
    const TerrainSpec& spec = source.spec;
    const std::vector<float>& heights = source.heights;
    float slopeX = (terrain_height_at(spec, heights, pointX + step, pointZ) -
                    terrain_height_at(spec, heights, pointX - step, pointZ)) /
                   (2 * step);
    float slopeZ = (terrain_height_at(spec, heights, pointX, pointZ + step) -
                    terrain_height_at(spec, heights, pointX, pointZ - step)) /
                   (2 * step);
    float length = sqrtf(slopeX * slopeX + 1 + slopeZ * slopeZ);
    normal[0] = -slopeX / length;
    normal[1] = 1 / length;
    normal[2] = -slopeZ / length;
}

static void terrain_tile_grid(const TerrainSource& source, const TerrainTile& tile, int cellsX, int cellsZ,
                              ImpSurf& surface) {
    for (int row = 0; row <= cellsZ; row++)
        for (int column = 0; column <= cellsX; column++) {
            float pointX = tile.x0 + tile.width * column / cellsX, pointZ = tile.z0 + tile.depth * row / cellsZ,
                  step = std::max(source.spec.spacing, 0.25f);
            ImpVert vertex{};
            vertex.position[0] = pointX - tile.x0;
            vertex.position[1] = terrain_height_at(source.spec, source.heights, pointX, pointZ);
            vertex.position[2] = pointZ - tile.z0;
            terrain_normal_at(source, pointX, pointZ, step, vertex.normal);
            vertex.uv[0] = (float)column / cellsX;
            vertex.uv[1] = (float)row / cellsZ;
            surface.vertices.push_back(vertex);
        }
    for (int row = 0; row < cellsZ; row++)
        for (int column = 0; column < cellsX; column++) {
            uint32_t topLeft = row * (cellsX + 1) + column, topRight = topLeft + 1, bottomLeft = topLeft + cellsX + 1,
                     bottomRight = bottomLeft + 1;
            surface.indices.insert(surface.indices.end(),
                                   {topLeft, bottomLeft, bottomRight, topLeft, bottomRight, topRight});
        }
}

// Layers of one slot share a texture, so a tile seldom has to drop one (that shows as a straight edge).
static std::vector<size_t> terrain_slots(const TerrainSpec& spec) {
    size_t count = spec.layers.size();
    std::vector<size_t> slotOf(count);
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        slotOf[layerIndex] = layerIndex;
        for (size_t other = 0; other < count; other++)
            if (spec.layers[other].slot == spec.layers[layerIndex].slot) {
                slotOf[layerIndex] = other;
                break;
            }
        for (size_t other = 0; other < count; other++)
            if (spec.layers[other].name == spec.layers[layerIndex].slot) {
                slotOf[layerIndex] = other;
                break;
            }
    }
    return slotOf;
}

static void terrain_mask_texel(const TerrainSource& source, const TerrainTile& tile, int maskSize, int px, int py,
                               const std::vector<size_t>& slotOf, std::vector<float>& weight, float* keep,
                               std::vector<double>& shares) {
    const TerrainSpec& spec = source.spec;
    size_t count = spec.layers.size();
    TerrainPoint point = terrain_point(source, tile.x0 + (float)px / (maskSize - 1) * tile.width,
                                       tile.z0 + (float)py / (maskSize - 1) * tile.depth);

    float sum = 0, best = 0;
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        weight[layerIndex] = terrain_layer_weight(source, layerIndex, point);
        weight[layerIndex] = std::max(weight[layerIndex], 0.f);
        sum += weight[layerIndex];
    }
    if (sum <= 0.001f && count) {
        weight[0] = 1;
        sum = 1;
    }

    // Without baked relief, noise decides where layers meet, so edges break up into patches.
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        weight[layerIndex] /= sum;
        if (weight[layerIndex] > 0.001f) {
            int seed = 97 + 13 * (int)slotOf[layerIndex];
            // The noise stays near 0.5, so it is stretched; scaled by the weight so a type that barely belongs
            // here stays out.
            float noise = 0.6f * paint_fbm(point.pointX / 1.7f, point.pointZ / 1.7f, seed) +
                          0.4f * paint_fbm(point.pointX / 9, point.pointZ / 9, seed + 5);
            weight[layerIndex] += std::clamp((noise - 0.5f) * 3.2f + 0.5f, 0.f, 1.f) *
                                  std::max(spec.look.heightBlend, 0.35f) * 1.4f * std::min(weight[layerIndex] * 4, 1.f);
        }
        best = std::max(best, weight[layerIndex]);
    }

    for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
        keep[layerIndex] = std::max(weight[layerIndex] - (best - std::max(spec.look.heightBlend, 0.02f)), 0.f);
        shares[layerIndex] += keep[layerIndex];
    }
}

static void terrain_mask_weights(const TerrainSource& source, const TerrainTile& tile, int maskSize,
                                 const std::vector<size_t>& slotOf, std::vector<float>& keepOf,
                                 std::vector<double>& share) {
    size_t count = source.spec.layers.size();
    keepOf.assign((size_t)maskSize * maskSize * count, 0.f);
    int maskWorkers = std::clamp((int)std::thread::hardware_concurrency(), 1, 32);
    std::vector<std::vector<double>> maskShares(maskWorkers, std::vector<double>(count, 0));
    auto mask_rows = [&](int worker) {
        std::vector<float> weight(count);
        for (int py = worker; py < maskSize; py += maskWorkers)
            for (int px = 0; px < maskSize; px++)
                terrain_mask_texel(source, tile, maskSize, px, py, slotOf, weight,
                                   &keepOf[((size_t)py * maskSize + px) * count], maskShares[worker]);
    };
    std::vector<std::thread> maskThreads;
    for (int worker = 0; worker < maskWorkers; worker++)
        maskThreads.emplace_back(mask_rows, worker);
    for (auto& thread : maskThreads)
        thread.join();
    for (auto& part : maskShares)
        for (size_t layerIndex = 0; layerIndex < count; layerIndex++)
            share[layerIndex] += part[layerIndex];
}

struct TerrainRanking {
    std::vector<double> slotShare;
    std::vector<size_t> order;  // strongest first
    size_t kept = 0;
    std::vector<int> target;  // per layer: the mask channel its weight goes to
};

// Keeps the five strongest; a dropped slot goes to its named fallback, else its surface kind, else the strongest.
static TerrainRanking terrain_rank_slots(const TerrainSpec& spec, const std::vector<size_t>& slotOf,
                                         const std::vector<double>& share) {
    size_t count = spec.layers.size();
    TerrainRanking ranking;
    ranking.slotShare.assign(count, 0);
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++)
        ranking.slotShare[slotOf[layerIndex]] += share[layerIndex];
    std::vector<size_t>& order = ranking.order;
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++)
        if (slotOf[layerIndex] == layerIndex)
            order.push_back(layerIndex);
    const std::vector<double>& slotShare = ranking.slotShare;
    std::sort(order.begin(), order.end(), [&](size_t left, size_t right) {
        return slotShare[left] != slotShare[right] ? slotShare[left] > slotShare[right] : left < right;
    });
    size_t kept = std::min<size_t>(5, order.size());
    ranking.kept = kept;
    std::vector<int>& target = ranking.target;
    target.assign(count, 0);
    for (size_t rank = 0; rank < kept; rank++)
        target[order[rank]] = (int)rank;
    for (size_t rank = kept; rank < order.size(); rank++) {
        bool found = false;
        for (size_t keptRank = 0; keptRank < kept && !found; keptRank++)
            if (spec.layers[order[keptRank]].name == spec.layers[order[rank]].fallback) {
                target[order[rank]] = (int)keptRank;
                found = true;
            }
        for (size_t keptRank = 0; keptRank < kept && !found; keptRank++)
            if (spec.layers[order[keptRank]].surface == spec.layers[order[rank]].surface) {
                target[order[rank]] = (int)keptRank;
                found = true;
            }
    }
    for (size_t layerIndex = 0; layerIndex < count; layerIndex++)
        target[layerIndex] = target[slotOf[layerIndex]];
    return ranking;
}

static void terrain_log_dropped(Log& log, const TerrainSpec& spec, const TerrainRanking& ranking,
                                const TerrainTile& tile) {
    const std::vector<size_t>& order = ranking.order;
    double all = 0;
    std::string dropped;
    for (size_t rank = 0; rank < order.size(); rank++)
        all += ranking.slotShare[order[rank]];
    for (size_t rank = ranking.kept; rank < order.size(); rank++)
        if (all > 0 && ranking.slotShare[order[rank]] / all > 0.002) {
            char part[96];
            snprintf(part, sizeof part, " %s %.1f%%", spec.layers[order[rank]].name.c_str(),
                     ranking.slotShare[order[rank]] / all * 100);
            dropped += part;
        }
    if (!dropped.empty())
        logln(log,
              "terrain tile " + std::to_string(tile.column) + " " + std::to_string(tile.row) + " drops:" + dropped);
}

// Mask texels sit on the tile's edges so neighbours meet in the same values; the uv becomes metres from half a
// texel in (the shader only scales it).
static void terrain_mask(const TerrainRanking& ranking, const std::vector<float>& keepOf, size_t count, int maskSize,
                         const TerrainTile& tile, ImpSurf& surface) {
    Img mask;
    mask.width = mask.height = maskSize;
    mask.alpha = true;
    mask.pixels.assign((size_t)maskSize * maskSize * 4, 0);
    for (size_t texel = 0; texel < (size_t)maskSize * maskSize; texel++) {
        float into[5] = {0, 0, 0, 0, 0}, total = 0;
        for (size_t layerIndex = 0; layerIndex < count; layerIndex++) {
            into[ranking.target[layerIndex]] += keepOf[texel * count + layerIndex];
            total += keepOf[texel * count + layerIndex];
        }
        if (total <= 0) {
            into[0] = 1;
            total = 1;
        }
        uint8_t* out = &mask.pixels[texel * 4];  // b g r a = layers 3, 2, 1, 4
        out[2] = (uint8_t)std::clamp(into[1] / total * 255.f + 0.5f, 0.f, 255.f);
        out[1] = (uint8_t)std::clamp(into[2] / total * 255.f + 0.5f, 0.f, 255.f);
        out[0] = (uint8_t)std::clamp(into[3] / total * 255.f + 0.5f, 0.f, 255.f);
        out[3] = (uint8_t)std::clamp(into[4] / total * 255.f + 0.5f, 0.f, 255.f);
    }
    surface.layerMask = mask;
    surface.layerMaskTile = (float)(maskSize - 1) / (maskSize * tile.width);
    float inset = 0.5f * tile.width / (maskSize - 1);
    for (auto& vertex : surface.vertices) {
        vertex.uv[0] = inset + vertex.uv[0] * tile.width;
        vertex.uv[1] = inset + vertex.uv[1] * tile.depth;
    }
}

static void terrain_kept_layers(const Vfs& vfs, const TerrainSpec& spec, const TerrainRanking& ranking, float width,
                                ImpSurf& surface) {
    for (size_t rank = 0; rank < ranking.kept; rank++) {
        const TerrainLayer& from = spec.layers[ranking.order[rank]];
        auto game = [](const std::string& source) {
            return source.rfind("game:", 0) == 0 ? source.substr(5) : std::string();
        };
        ImpSurf::Layer layer;
        layer.albedo = game(from.albedo);
        layer.normal = game(from.normal);
        std::string base = layer.albedo.size() > 4 && layer.albedo.compare(layer.albedo.size() - 4, 4, "_alb") == 0
                               ? layer.albedo.substr(0, layer.albedo.size() - 4)
                               : layer.albedo;
        if (!base.empty() && vfs.exists("textures/" + base + "_smap.dds"))
            layer.smoothness = base + "_smap";
        // Whole repeats per tile: the texture runs on into the next tile.
        layer.tile = std::max(roundf(width / std::max(from.tile, 0.25f)), 1.f) / width;
        layer.color[0] = from.tint[2];
        layer.color[1] = from.tint[1];
        layer.color[2] = from.tint[0];  // tint is stored b g r
        surface.layers.push_back(layer);
    }
}

static void terrain_layered_tile(Editor& editor, const TerrainSource& source, const TerrainTile& tile, ImpSurf& surface,
                                 std::vector<double>& share) {
    const TerrainSpec& spec = source.spec;
    int maskSize = std::clamp(tile.farTile ? spec.maskTexels / 4 : spec.maskTexels, 16, 1024);
    std::vector<size_t> slotOf = terrain_slots(spec);
    std::vector<float> keepOf;
    terrain_mask_weights(source, tile, maskSize, slotOf, keepOf, share);
    TerrainRanking ranking = terrain_rank_slots(spec, slotOf, share);
    terrain_log_dropped(editor.log, spec, ranking, tile);
    terrain_mask(ranking, keepOf, spec.layers.size(), maskSize, tile, surface);
    terrain_kept_layers(editor.vfs, spec, ranking, tile.width, surface);
}

struct TerrainBakeScratch {
    std::vector<float> weight, colourOf, normalOf;
};

// Height blend: the layers' own relief raises their weight. A layer without weight here gets -1.
static float terrain_sample_layers(const TerrainSource& source, const TerrainPoint& point, const float ground[3],
                                   float sum, TerrainBakeScratch& scratch) {
    const TerrainSpec& spec = source.spec;
    std::vector<float>& weight = scratch.weight;
    float best = -1e9f;
    for (size_t layerIndex = 0; layerIndex < spec.layers.size(); layerIndex++) {
        if (weight[layerIndex] <= 0.001f) {
            weight[layerIndex] = -1;
            continue;
        }
        weight[layerIndex] /= sum;
        const TerrainLayer& layer = spec.layers[layerIndex];
        float* rgb = &scratch.colourOf[layerIndex * 3];
        float* nrm = &scratch.normalOf[layerIndex * 3];
        if (source.albedo[layerIndex].width)
            paint_sample(source.albedo[layerIndex], source.meanAlbedo[layerIndex].data(), point.pointX, point.pointY,
                         point.pointZ, layer.tile, ground, spec.look, 1301 * ((int)layerIndex + 1), rgb);
        else {
            rgb[0] = rgb[1] = rgb[2] = 0.45f;
        }
        for (int channel = 0; channel < 3; channel++)
            rgb[channel] *= layer.tint[channel];
        if (source.normal[layerIndex].width)
            paint_sample(source.normal[layerIndex], source.meanNormal[layerIndex].data(), point.pointX, point.pointY,
                         point.pointZ, layer.tile, ground, spec.look, 1301 * ((int)layerIndex + 1), nrm);
        else {
            nrm[0] = 1;
            nrm[1] = nrm[2] = 0.5f;
        }
        float reliefValue = source.relief[layerIndex].width
                                ? terrain_sample(source.relief[layerIndex], point.pointX / layer.tile,
                                                 point.pointZ / layer.tile, 1, true)
                                : 0.0722f * rgb[0] + 0.7152f * rgb[1] + 0.2126f * rgb[2];
        weight[layerIndex] += reliefValue * spec.look.heightBlend;
        best = std::max(best, weight[layerIndex]);
    }
    return best;
}

// Only when rules paint: weight-map imports stay as made.
static void terrain_variation(const TerrainSource& source, const TerrainPoint& point, float tint[3]) {
    const TerrainLook& look = source.spec.look;
    tint[0] = tint[1] = tint[2] = 1;
    if (!source.anyRule)
        return;
    float patch = (paint_fbm(point.pointX / 70, point.pointZ / 70, 31) - 0.5f) * 2 * look.macro,
          hue = (paint_fbm(point.pointX / 140, point.pointZ / 140, 47) - 0.5f) * look.macro;
    float hollow = 1 - look.cavity * std::clamp(-point.convex / 1.2f, 0.f, 1.f);
    tint[0] = (1 + patch - hue) * hollow;
    tint[1] = (1 + patch + hue) * hollow;
    tint[2] = (1 + patch) * hollow;
}

static void terrain_bake_texel(const TerrainSource& source, const TerrainTile& tile, int px, int py, Img& colour,
                               Img& bump, TerrainBakeScratch& scratch, std::vector<double>& share) {
    const TerrainSpec& spec = source.spec;
    int texels = tile.texels;
    TerrainPoint point =
        terrain_point(source, tile.x0 + (px + 0.5f) / texels * tile.width, tile.z0 + (py + 0.5f) / texels * tile.depth);
    float ground[3];
    terrain_normal_at(source, point.pointX, point.pointZ, std::max(source.cellX, 0.25f), ground);

    std::vector<float>& weight = scratch.weight;
    float sum = 0;
    for (size_t layerIndex = 0; layerIndex < spec.layers.size(); layerIndex++) {
        weight[layerIndex] = terrain_layer_weight(source, layerIndex, point);
        sum += weight[layerIndex];
    }
    if (sum <= 0.001f && !spec.layers.empty()) {
        weight[0] = 1;
        sum = 1;
    }
    float best = terrain_sample_layers(source, point, ground, sum, scratch);

    float mix[3] = {0, 0, 0}, nmix[3] = {0, 0, 0}, total = 0;
    for (size_t layerIndex = 0; layerIndex < spec.layers.size(); layerIndex++) {
        if (weight[layerIndex] < 0)
            continue;
        float keep = std::max(weight[layerIndex] - (best - std::max(spec.look.heightBlend, 0.02f)), 0.f);
        share[layerIndex] += keep;
        total += keep;
        for (int channel = 0; channel < 3; channel++) {
            mix[channel] += keep * scratch.colourOf[layerIndex * 3 + channel];
            nmix[channel] += keep * scratch.normalOf[layerIndex * 3 + channel];
        }
    }
    if (total <= 0) {
        total = 1;
        mix[0] = 0.33f;
        mix[1] = 0.38f;
        mix[2] = 0.35f;
        nmix[0] = 1;
        nmix[1] = 0.5f;
        nmix[2] = 0.5f;
    }
    float tint[3];
    terrain_variation(source, point, tint);

    uint8_t* out = &colour.pixels[((size_t)py * texels + px) * 4];
    uint8_t* outNormal = &bump.pixels[((size_t)py * texels + px) * 4];
    for (int channel = 0; channel < 3; channel++) {
        out[channel] = (uint8_t)std::clamp(mix[channel] / total * tint[channel] * 255.f, 0.f, 255.f);
        outNormal[channel] = (uint8_t)std::clamp(nmix[channel] / total * 255.f, 0.f, 255.f);
    }
}

static Img terrain_half(const Img& image) {
    Img half;
    half.width = image.width / 2;
    half.height = image.height / 2;
    half.pixels.resize((size_t)half.width * half.height * 4);
    for (int halfY = 0; halfY < half.height; halfY++)
        for (int halfX = 0; halfX < half.width; halfX++)
            for (int channel = 0; channel < 4; channel++) {
                const uint8_t* from = &image.pixels[((size_t)(2 * halfY) * image.width + 2 * halfX) * 4 + channel];
                half.pixels[((size_t)halfY * half.width + halfX) * 4 + channel] =
                    (uint8_t)((from[0] + from[4] + from[(size_t)image.width * 4] + from[(size_t)image.width * 4 + 4] +
                               2) /
                              4);
            }
    return half;
}

static void terrain_baked_tile(const TerrainSource& source, const TerrainTile& tile, ImpScene& tileScene,
                               ImpSurf& surface, std::vector<double>& share) {
    const TerrainSpec& spec = source.spec;
    int texels = tile.texels;
    Img colour, bump;
    colour.width = colour.height = bump.width = bump.height = texels;
    colour.pixels.assign((size_t)texels * texels * 4, 255);
    bump.pixels.assign(colour.pixels.size(), 255);
    int workers = std::clamp((int)std::thread::hardware_concurrency(), 1, 32);
    std::vector<std::vector<double>> shares(workers, std::vector<double>(spec.layers.size(), 0));
    auto bake_rows = [&](int worker) {
        TerrainBakeScratch scratch;
        scratch.weight.resize(spec.layers.size());
        scratch.colourOf.resize(spec.layers.size() * 3);
        scratch.normalOf.resize(spec.layers.size() * 3);
        for (int py = worker; py < texels; py += workers)
            for (int px = 0; px < texels; px++)
                terrain_bake_texel(source, tile, px, py, colour, bump, scratch, shares[worker]);
    };
    std::vector<std::thread> threads;
    for (int worker = 0; worker < workers; worker++)
        threads.emplace_back(bake_rows, worker);
    for (auto& thread : threads)
        thread.join();
    for (auto& part : shares)
        for (size_t layerIndex = 0; layerIndex < share.size(); layerIndex++)
            share[layerIndex] += part[layerIndex];
    tileScene.embedded.push_back(terrain_tga(colour));
    surface.albedo = "#0";

    // The tiled detail normal carries the close-up bumps, so the tile's normal map can be smaller than the colour.
    while (source.anyNormal && spec.normalTexels > 0 && bump.width > spec.normalTexels && bump.width > 64)
        bump = terrain_half(bump);
    if (source.anyNormal) {
        tileScene.embedded.push_back(terrain_tga(bump));
        surface.normal = "#1";
    }
}

static void terrain_game_material(const TerrainSpec& spec, const std::vector<double>& share, ImpOptions& opt) {
    size_t dominant = std::max_element(share.begin(), share.end()) - share.begin();
    std::string surfaceType = spec.layers.empty() ? "ground" : spec.layers[dominant].surface;
    opt.gameMaterial = "ground";
    opt.gameMaterialId = 9;
    for (auto& known : kImpGameMats)
        if (surfaceType == known.name) {
            opt.gameMaterial = known.name;
            opt.gameMaterialId = known.id;
        }
}

// A re-baked tile (regionOnly) keeps its placement.
static bool terrain_place_tile(Editor& editor, Renderer& renderer, const TerrainSpec& spec, const TerrainTile& tile,
                               const std::string& model, const M4d& conversion, const SceneOptions& sceneOptions,
                               bool collision, bool regionOnly) {
    double corner[3] = {spec.origin[0] + tile.x0, spec.origin[1], spec.origin[2] + tile.z0};
    float position[3];
    conversion.point(corner, position);
    for (int axis = 0; axis < 3; axis++)
        position[axis] += sceneOptions.offset[axis];
    float rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
    bool already = false;
    if (regionOnly)
        if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
            for (auto& object : visuals->kids)
                if (gets(&object, "model_name") == model) {
                    already = true;
                    break;
                }
    if (already) {
        drop_model(renderer, model);
        return true;
    }
    return place_model(editor, renderer, model, position, collision, rotation, scale, false, false) >= 0;
}

struct TerrainImportRun {
    std::string name;
    int nearTexels = 0, farTexels = 0;
    bool regionOnly = false;
    ImpOptions opt;
    M4d conversion;
    size_t triangles = 0;
};

static bool terrain_import_tile(Editor& editor, Renderer& renderer, const TerrainSource& source,
                                const SceneOptions& sceneOptions, TerrainTile& tile, TerrainImportRun& run,
                                std::string& report) {
    const TerrainSpec& spec = source.spec;
    tile.farTile =
        spec.nearArea[2] > spec.nearArea[0] && (tile.x0 + tile.width < spec.nearArea[0] || tile.x0 > spec.nearArea[2] ||
                                                tile.z0 + tile.depth < spec.nearArea[1] || tile.z0 > spec.nearArea[3]);
    tile.texels = tile.farTile ? run.farTexels : run.nearTexels;
    ImpOptions& opt = run.opt;
    opt.maxTexture = tile.texels;
    opt.collision = !tile.farTile || spec.collisionFar;
    float spacing = tile.farTile && spec.spacingFar > 0 ? spec.spacingFar : spec.spacing;
    int cellsX = std::clamp((int)ceilf(tile.width / spacing), 1, 255),
        cellsZ = std::clamp((int)ceilf(tile.depth / spacing), 1, 255);
    ImpScene tileScene;
    ImpSurf surface;
    surface.name = "ground";
    surface.detailAlbedo = spec.detailAlbedo;
    surface.detailNormal = spec.detailNormal;
    surface.detailLerp = spec.detailLerp;
    surface.detailNormalScale = spec.detailNormalScale;
    // The uv 0..1 spans the tile: repeats = tile metres / repeat metres.
    surface.detailTile = spec.tile / std::max(spec.detailRepeat, 0.1f);
    surface.detailNormalTile = spec.tile / std::max(spec.detailNormalRepeat, 0.1f);
    terrain_tile_grid(source, tile, cellsX, cellsZ, surface);
    std::vector<double> share(spec.layers.size(), 0);
    if (spec.layered)
        terrain_layered_tile(editor, source, tile, surface, share);
    else
        terrain_baked_tile(source, tile, tileScene, surface, share);
    terrain_game_material(spec, share, opt);

    run.triangles += surface.indices.size() / 3;
    tileScene.surf.push_back(surface);
    imp_to_engine(tileScene);
    std::string model = run.name + "/terrain_" + std::to_string(tile.column) + "_" + std::to_string(tile.row);
    bool written = false;
    std::string line = imp_write(editor, renderer, tileScene, model, opt, written);
    if (!written) {
        report += "  " + model + ": " + line + "\n";
        return false;
    }
    return terrain_place_tile(editor, renderer, spec, tile, model, run.conversion, sceneOptions, opt.collision,
                              run.regionOnly);
}

// A new project's ground plate is only a placeholder; the test must match the light baker's.
static void terrain_remove_plate(Editor& editor, Renderer& renderer, int placed, std::string& report) {
    std::vector<Sel> plates;
    if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int index = 0; index < (int)visuals->kids.size(); index++) {
            std::string model = gets(&visuals->kids[index], "model_name");
            if (model.rfind("import/", 0) == 0 && model.size() > 8 &&
                model.compare(model.size() - 8, 8, "_terrain") == 0 && model.find("/terrain_") == std::string::npos)
                plates.push_back({L_VISUAL, index});
        }
    if (placed > 0 && !plates.empty()) {
        delete_objects(editor, renderer, plates);
        report += "  the new project's ground plate removed (spawns still stand at its height)\n";
    }
}

static int terrain_power_of_two(int wanted) {
    int value = 64;
    while (value * 2 <= std::clamp(wanted, 64, 2048))
        value *= 2;
    return value;
}

std::string terrain_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                           const SceneOptions& sceneOptions, bool& ok) {
    ok = false;
    if (!editor.project.loaded)
        return "open the map the ground goes into first";
    TerrainSource source;
    TerrainSpec& spec = source.spec;
    std::string err;
    if (!terrain_spec(file, spec, err) || !terrain_heights(spec, source.heights, err))
        return "terrain import failed: " + err;
    auto start = std::chrono::steady_clock::now();
    std::string report;
    terrain_load_layers(editor.vfs, source, report);
    terrain_prepare_ground(source);

    int tilesX = (int)ceilf(spec.size[0] / spec.tile - 0.001f), tilesZ = (int)ceilf(spec.size[1] / spec.tile - 0.001f);
    TerrainImportRun run;
    run.name = name;
    run.nearTexels = terrain_power_of_two(spec.texels);
    run.farTexels = spec.texelsFar > 0 ? terrain_power_of_two(spec.texelsFar) : run.nearTexels;
    run.opt = sceneOptions.imp;
    run.opt.collision = true;
    run.opt.maxTexture = run.nearTexels;
    run.opt.autoSurface = false;
    run.conversion = scene_conversion(run.opt, false);
    run.regionOnly = spec.region[2] > spec.region[0];
    int placed = 0;
    begin_command(editor.project, "Import terrain " + name);
    for (int tileRow = 0; tileRow < tilesZ; tileRow++)
        for (int tileColumn = 0; tileColumn < tilesX; tileColumn++) {
            TerrainTile tile;
            tile.column = tileColumn;
            tile.row = tileRow;
            tile.x0 = tileColumn * spec.tile;
            tile.z0 = tileRow * spec.tile;
            tile.width = std::min(spec.tile, spec.size[0] - tile.x0);
            tile.depth = std::min(spec.tile, spec.size[1] - tile.z0);
            if (run.regionOnly && (tile.x0 + tile.width < spec.region[0] || tile.x0 > spec.region[2] ||
                                   tile.z0 + tile.depth < spec.region[1] || tile.z0 > spec.region[3]))
                continue;
            if (terrain_import_tile(editor, renderer, source, sceneOptions, tile, run, report))
                placed++;
        }
    terrain_remove_plate(editor, renderer, placed, report);
    index_restart(editor.assets);
    rebuild(editor, renderer);

    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    char head[300];
    snprintf(head, sizeof head,
             "terrain %s: %d x %d heightmap, %.0f x %.0f m, %d of %d tiles placed, %d triangles, %d px per tile, %d "
             "layers, %.1f s\n",
             name.c_str(), spec.columns, spec.rows, spec.size[0], spec.size[1], placed, tilesX * tilesZ,
             (int)run.triangles, run.nearTexels, (int)spec.layers.size(), seconds);
    ok = placed > 0;
    editor.log.status = head;
    return head + report;
}
