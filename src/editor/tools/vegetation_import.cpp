#include "tools/vegetation_import.h"
#include "app/commands.h"
#include "app/editor.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "project/edits.h"
#include "project/project.h"
#include "render/models.h"
#include "render/scene.h"
#include "tools/scene_import.h"

static const float kVegCell = 64;

static bool veg_read_model(const std::string& file, ImpScene& scene, std::string& err) {
    std::string ext = fs::u8path(file).extension().u8string();
    for (auto& letter : ext)
        letter = (char)tolower((unsigned char)letter);
    try {
        if (ext == ".obj")
            imp_obj(fs::u8path(file), scene);
        else if (ext == ".gltf" || ext == ".glb")
            imp_gltf(fs::u8path(file), scene);
        else if (ext == ".fbx")
            imp_fbx(fs::u8path(file), scene);
        else {
            err = "unknown plant model format " + ext;
            return false;
        }
    } catch (const std::exception& error) {
        err = error.what();
        return false;
    }
    if (scene.surf.empty()) {
        err = scene.err.empty() ? "no triangles" : scene.err;
        return false;
    }
    imp_to_engine(scene);
    return true;
}

struct VegRun {
    std::string name;
    ImpOptions base;
    M4d toEngine, fromEngine;
    float offset[3] = {0, 0, 0};
    std::string report;
    int placed = 0, batched = 0, cells = 0;
};

// An instance is [x, y, z, yaw degrees, scale] or [x, y, z, qx, qy, qz, qw, sx, sy, sz], in the glTF frame.
static M4d veg_placement(const VegRun& run, const JVal& entry) {
    M4d move = M4d::translate(entry[(size_t)0].as_double(), entry[(size_t)1].as_double(), entry[(size_t)2].as_double());
    if (entry.items.size() >= 10) {
        double qx = entry[(size_t)3].as_double();
        double qy = entry[(size_t)4].as_double();
        double qz = entry[(size_t)5].as_double();
        double qw = entry[(size_t)6].as_double(1);
        M4d turn;
        turn.cells[0] = 1 - 2 * (qy * qy + qz * qz);
        turn.cells[1] = 2 * (qx * qy + qz * qw);
        turn.cells[2] = 2 * (qx * qz - qy * qw);
        turn.cells[4] = 2 * (qx * qy - qz * qw);
        turn.cells[5] = 1 - 2 * (qx * qx + qz * qz);
        turn.cells[6] = 2 * (qy * qz + qx * qw);
        turn.cells[8] = 2 * (qx * qz + qy * qw);
        turn.cells[9] = 2 * (qy * qz - qx * qw);
        turn.cells[10] = 1 - 2 * (qx * qx + qy * qy);
        return run.toEngine * move * turn *
               M4d::scale(entry[(size_t)7].as_double(1), entry[(size_t)8].as_double(1), entry[(size_t)9].as_double(1)) *
               run.fromEngine;
    }
    double scale = entry[(size_t)4].as_double(1);
    return run.toEngine * move * M4d::euler_xyz_deg(0, entry[(size_t)3].as_double(0), 0) *
           M4d::scale(scale, scale, scale) * run.fromEngine;
}

// "trunk" collides only on opaque surfaces: alpha-tested leaves let players through.
static void veg_place_single(Editor& editor, Renderer& renderer, VegRun& run, const JVal& plant, const ImpScene& model,
                             const std::string& plantName, const std::string& rule) {
    bool hasOpaque =
        std::any_of(model.surf.begin(), model.surf.end(), [](const ImpSurf& surface) { return !surface.alphaTest; });
    ImpOptions opt = run.base;
    opt.collision = rule != "none" && (rule == "full" || hasOpaque);
    opt.collisionSkipAlpha = rule == "trunk";
    opt.gameMaterial = "wood_tree";
    opt.gameMaterialId = 43;
    std::string modelName = run.name + "/" + plantName;
    bool written = false;
    ImpScene copy = model;
    std::string line = imp_write(editor, renderer, copy, modelName, opt, written);
    if (!written) {
        run.report += "  " + plantName + ": " + line + "\n";
        return;
    }
    for (auto& entry : plant["instances"].items) {
        float position[3];
        float rotation[3];
        float scale[3];
        scene_decompose(veg_placement(run, entry), position, rotation, scale);
        for (int coord = 0; coord < 3; coord++)
            position[coord] += run.offset[coord];
        if (place_model(editor, renderer, modelName, position, opt.collision, rotation, scale, false, false) >= 0)
            run.placed++;
    }
}

// Small plants merge per cell: thousands of single objects would cost one draw and one cull each.
// Vertices are relative to the cell's corner, where its model is placed.
static std::map<std::pair<int, int>, ImpScene> veg_batch_cells(VegRun& run, const JVal& plant, const ImpScene& model) {
    std::map<std::pair<int, int>, ImpScene> byCell;
    for (auto& entry : plant["instances"].items) {
        M4d where = veg_placement(run, entry);
        std::pair<int, int> cell{(int)floor(where.cells[12] / kVegCell), (int)floor(where.cells[14] / kVegCell)};
        ImpScene& target = byCell[cell];
        if (target.surf.empty()) {
            target.surf = model.surf;
            for (auto& surface : target.surf) {
                surface.vertices.clear();
                surface.indices.clear();
            }
            target.embedded = model.embedded;
        }
        double cellX = cell.first * kVegCell;
        double cellZ = cell.second * kVegCell;
        for (size_t surfaceIndex = 0; surfaceIndex < model.surf.size(); surfaceIndex++) {
            const ImpSurf& from = model.surf[surfaceIndex];
            ImpSurf& into = target.surf[surfaceIndex];
            uint32_t first = (uint32_t)into.vertices.size();
            for (const ImpVert& vertex : from.vertices) {
                double position[3] = {vertex.position[0], vertex.position[1], vertex.position[2]};
                double normal[3] = {vertex.normal[0], vertex.normal[1], vertex.normal[2]};
                ImpVert moved = vertex;
                where.point(position, moved.position);
                where.normal(normal, moved.normal);
                moved.position[0] -= (float)cellX;
                moved.position[2] -= (float)cellZ;
                into.vertices.push_back(moved);
            }
            for (uint32_t index : from.indices)
                into.indices.push_back(first + index);
        }
        run.batched++;
    }
    return byCell;
}

static void veg_place_cells(Editor& editor, Renderer& renderer, VegRun& run, const std::string& plantName,
                            std::map<std::pair<int, int>, ImpScene>& byCell) {
    ImpOptions opt = run.base;
    opt.collision = false;
    for (auto& [cell, cellScene] : byCell) {
        std::string modelName =
            run.name + "/" + plantName + "_cell_" + std::to_string(cell.first) + "_" + std::to_string(cell.second);
        bool written = false;
        std::string line = imp_write(editor, renderer, cellScene, modelName, opt, written);
        if (!written) {
            run.report += "  " + modelName + ": " + line + "\n";
            continue;
        }
        float position[3] = {(float)(cell.first * kVegCell) + run.offset[0], run.offset[1],
                             (float)(cell.second * kVegCell) + run.offset[2]};
        float rotation[3] = {0, 0, 0};
        float scale[3] = {1, 1, 1};
        if (place_model(editor, renderer, modelName, position, false, rotation, scale, false, false) >= 0)
            run.cells++;
    }
}

std::string vegetation_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                              const SceneOptions& sceneOpt, bool& ok) {
    ok = false;
    if (!editor.project.loaded)
        return "open the map the plants go into first";
    std::vector<uint8_t> bytes;
    if (!file_bytes(file, bytes))
        return "cannot open " + file.u8string();
    std::string json(bytes.begin(), bytes.end());
    const char* at = json.c_str();
    JVal root;
    if (!json_parse(at, at + json.size(), root) || root.type != JVal::OBJ)
        return "the vegetation description is not JSON";
    auto start = std::chrono::steady_clock::now();
    fs::path dir = file.parent_path();
    VegRun run;
    run.name = name;
    run.base = sceneOpt.imp;
    std::map<std::string, std::string> pool;
    run.base.materialPool = &pool;
    run.toEngine = scene_conversion(run.base, false);
    run.fromEngine = scene_conversion(run.base, true);
    std::copy(sceneOpt.offset, sceneOpt.offset + 3, run.offset);
    int plants = 0;
    begin_command(editor.project, "Import vegetation " + name);
    for (auto& plant : root["plants"].items) {
        // Materials are named after the plant so plants never share them by accident.
        std::string plantName =
            imp_safe(plant["name"].text.empty() ? "plant_" + std::to_string(plants) : plant["name"].text);
        std::string err;
        ImpScene model;
        if (!veg_read_model((dir / fs::u8path(plant["model"].text)).u8string(), model, err)) {
            run.report += "  " + plantName + ": " + err + "\n";
            continue;
        }
        plants++;
        for (auto& surface : model.surf)
            surface.materialKey = "plant:" + plantName + ":" + surface.name;
        std::string rule = plant["collision"].text.empty() ? "trunk" : plant["collision"].text;
        bool batch = plant["batch"].type == JVal::BOOL && plant["batch"].number != 0;
        if (!batch) {
            veg_place_single(editor, renderer, run, plant, model, plantName, rule);
            continue;
        }
        std::map<std::pair<int, int>, ImpScene> byCell = veg_batch_cells(run, plant, model);
        veg_place_cells(editor, renderer, run, plantName, byCell);
    }

    index_restart(editor.assets);
    rebuild(editor, renderer);
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    char head[300];
    snprintf(head, sizeof head, "vegetation %s: %d plants, %d placed singly, %d merged into %d cells, %.1f s\n",
             name.c_str(), plants, run.placed, run.batched, run.cells, seconds);
    ok = plants > 0;
    editor.log.status = head;
    return head + run.report;
}
