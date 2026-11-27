// The client's collision octree holds 8192 nodes; many small objects over a big map overflow it and crash.
#include "tools/merge_collision.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/collision_read.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "project/editor_data.h"
#include "project/edits.h"
#include "project/lists.h"
#include "project/project.h"
#include "render/models.h"
#include "tools/terrain_sculpt.h"

static const MergeMesh& merge_mesh(const Vfs& vfs, const std::string& model) {
    static std::map<std::string, MergeMesh> cache;
    auto hit = cache.find(model);
    if (hit != cache.end())
        return hit->second;
    MergeMesh& mesh = cache[model];

    std::vector<uint8_t> vertexFile, indexFile;
    std::string base = "models/" + model + ".model/collision/";
    CollisionMesh collision;
    if (!vfs.read(base + "vertices", vertexFile, false) || !vfs.read(base + "indices", indexFile, false) ||
        !parse_collision(vertexFile, indexFile, {}, collision))
        return mesh;
    mesh.vertices = std::move(collision.positions);
    mesh.indices = std::move(collision.indices);

    // Lean stand-ins: merged meshes are unique geometry, not shared like a model's own collision.
    mesh = merge_lean(mesh, model_shelf(model).group == "Vegetation" || model.find("/merged/") != std::string::npos);
    return mesh;
}

MergeMesh merge_lean(const MergeMesh& mesh, bool tree) {
    if (mesh.vertices.empty())
        return mesh;

    XMFLOAT3 low = mesh.vertices[0], high = mesh.vertices[0];
    for (auto& point : mesh.vertices) {
        low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
    }
    MergeMesh lean;
    auto add_quad = [&](XMFLOAT3 corner0, XMFLOAT3 corner1, XMFLOAT3 corner2, XMFLOAT3 corner3) {
        uint32_t base = (uint32_t)lean.vertices.size();
        lean.vertices.insert(lean.vertices.end(), {corner0, corner1, corner2, corner3});
        lean.indices.insert(lean.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3, base, base + 2,
                                                 base + 1, base, base + 3, base + 2});
    };
    if (!tree) {
        float sx = (high.x - low.x) * 0.06f, sz = (high.z - low.z) * 0.06f;
        float x0 = low.x + sx, x1 = high.x - sx, z0 = low.z + sz, z1 = high.z - sz, y0 = low.y, y1 = high.y;
        add_quad({x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0});
        add_quad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1});
        add_quad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0});
        add_quad({x1, y0, z0}, {x1, y0, z1}, {x1, y1, z1}, {x1, y1, z0});
        add_quad({x0, y1, z0}, {x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1});
    } else {
        std::vector<XMFLOAT3> foot;
        for (auto& point : mesh.vertices)
            if (point.y < low.y + 3)
                foot.push_back(point);

        std::vector<std::vector<XMFLOAT3>> trunks;
        for (auto& point : foot) {
            bool joined = false;
            for (auto& trunk : trunks) {
                float cx = 0, cz = 0;
                for (auto& member : trunk) {
                    cx += member.x;
                    cz += member.z;
                }
                cx /= trunk.size();
                cz /= trunk.size();
                if ((point.x - cx) * (point.x - cx) + (point.z - cz) * (point.z - cz) < 1.2f * 1.2f) {
                    trunk.push_back(point);
                    joined = true;
                    break;
                }
            }
            if (!joined)
                trunks.push_back({point});
        }

        float top = std::min(high.y, low.y + 14);
        for (auto& trunk : trunks) {
            float cx = 0, cz = 0, radius = 0;
            for (auto& member : trunk) {
                cx += member.x;
                cz += member.z;
            }
            cx /= trunk.size();
            cz /= trunk.size();
            for (auto& member : trunk)
                radius = std::max(radius, sqrtf((member.x - cx) * (member.x - cx) + (member.z - cz) * (member.z - cz)));
            radius = std::clamp(radius * 0.85f, 0.12f, 0.7f);
            for (int side = 0; side < 8; side++) {
                float a0 = side * XM_2PI / 8, a1 = (side + 1) * XM_2PI / 8;
                XMFLOAT3 p0{cx + radius * cosf(a0), low.y, cz + radius * sinf(a0)},
                    p1{cx + radius * cosf(a1), low.y, cz + radius * sinf(a1)};
                add_quad(p0, p1, {p1.x, top, p1.z}, {p0.x, top, p0.z});
            }
        }
    }
    return lean;
}

static const MergeMesh& merge_mesh_full(const Settings& settings, const Vfs& vfs, const std::string& model) {
    static std::map<std::string, MergeMesh> cache;
    auto hit = cache.find(model);
    if (hit != cache.end())
        return hit->second;
    MergeMesh& mesh = cache[model];
    std::vector<uint8_t> vertexFile, indexFile;
    std::string base = "models/" + model + ".model/collision/";
    // Models imported this session are only in the overlay folder: the file index is built at start.
    auto read = [&](const std::string& path, std::vector<uint8_t>& out) {
        return vfs.read(path, out, false) || file_bytes(settings.overlay / fs::u8path(path), out);
    };
    CollisionMesh collision;
    if (!read(base + "vertices", vertexFile) || !read(base + "indices", indexFile) ||
        !parse_collision(vertexFile, indexFile, {}, collision))
        return mesh;
    mesh.vertices = std::move(collision.positions);
    mesh.indices = std::move(collision.indices);
    return mesh;
}

// Copies an existing collision entry of that kind so every field keeps its type; false if the map has none.
static bool place_collision_kind(Project& project, const std::string& model, const char* kind) {
    bc::Node* list = list_node(project, L_COLLISION);
    if (!list)
        return false;
    const std::string suffix = std::string(".model/") + kind;
    const bc::Node* templ = nullptr;
    for (auto& entry : list->kids) {
        std::string name = gets(&entry, "model_name");
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            templ = &entry;
            break;
        }
    }
    if (!templ)
        return false;
    bc::Node entry = *templ;
    strip_editor_fields(entry);
    float zero[3] = {0, 0, 0}, one[3] = {1, 1, 1};
    if (bc::Node* name = entry.child("model_name"))
        name->set_text("resources/models/" + model + suffix);
    setv(&entry, "position", zero);
    setv(&entry, "rotation", zero);
    setv(&entry, "scale", one);
    list->kids.push_back(entry);
    project.dirty = true;
    return true;
}

static const MergeMesh kNoMesh;

// Bushes and shrubs are walked through; trees collide on a prism per trunk, not bark and branches.
static const MergeMesh& merge_placed_mesh(const Editor& editor, const std::string& model) {
    std::string leaf = model.substr(model.rfind('/') + 1);
    if (leaf.find("bush") != std::string::npos || leaf.find("shrub") != std::string::npos)
        return kNoMesh;
    size_t treeAt = leaf.find("tree");
    while (treeAt != std::string::npos && treeAt > 0 && leaf[treeAt - 1] != '_')
        treeAt = leaf.find("tree", treeAt + 1);
    bool tree = treeAt != std::string::npos;  // sm_tree..., not street...
    static std::map<std::string, MergeMesh> trunks;
    if (tree && !trunks.count(model))
        trunks[model] = merge_lean(merge_mesh_full(editor.settings, editor.vfs, model), true);
    return tree ? trunks[model] : merge_mesh_full(editor.settings, editor.vfs, model);
}

static void merge_add_to_cell(const MergeMesh& mesh, const float position[3], const float rotation[3],
                              const float scale[3], float cell, std::map<std::pair<int, int>, ImpScene>& cells) {
    XMMATRIX world = XMMatrixScaling(scale[0], scale[1], scale[2]) * rotation_of(rotation) *
                     XMMatrixTranslation(position[0], position[1], position[2]);
    ImpScene& scene = cells[{(int)floorf(position[0] / cell), (int)floorf(position[2] / cell)}];
    if (scene.surf.empty()) {
        scene.surf.resize(1);
        scene.surf[0].name = "game_terrain__04_base_final";
        scene.surf[0].gameMaterial = "concrete";
        scene.surf[0].gameMaterialId = 19;
    }
    ImpSurf& surface = scene.surf[0];
    uint32_t base = (uint32_t)surface.vertices.size();
    for (const XMFLOAT3& point : mesh.vertices) {
        ImpVert vertex{};
        XMFLOAT3 worldPoint;
        XMStoreFloat3(&worldPoint, XMVector3TransformCoord(XMLoadFloat3(&point), world));
        vertex.position[0] = worldPoint.x;
        vertex.position[1] = worldPoint.y;
        vertex.position[2] = worldPoint.z;
        vertex.normal[1] = 1;
        surface.vertices.push_back(vertex);
    }
    for (uint32_t index : mesh.indices)
        surface.indices.push_back(base + index);
}

// For imported maps of tens of thousands of objects: the project's lists hold 65 535 entries.
std::string merge_placed_collision(Editor& editor, Renderer& renderer, const std::string& prefix, float cell,
                                   bool& ok) {
    ok = false;
    bc::Node* visuals = list_node(editor.project, L_VISUAL);
    bc::Node* collisions = list_node(editor.project, L_COLLISION);
    if (!visuals || !collisions || prefix.empty())
        return "open a map first (and name a model prefix)";

    std::map<std::pair<int, int>, ImpScene> cells;
    size_t objects = 0, triangles = 0;
    for (auto& visual : visuals->kids) {
        std::string model = gets(&visual, "model_name");
        if (model.rfind(prefix, 0) != 0)
            continue;
        const MergeMesh& mesh = merge_placed_mesh(editor, model);
        if (mesh.indices.empty())
            continue;
        float position[3], rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
        if (!getv(&visual, "position", position))
            continue;
        getv(&visual, "rotation", rotation);
        getv(&visual, "scale", scale);
        merge_add_to_cell(mesh, position, rotation, scale, cell, cells);
        objects++;
        triangles += mesh.indices.size() / 3;
    }

    size_t before = collisions->kids.size();
    collisions->kids.erase(std::remove_if(collisions->kids.begin(), collisions->kids.end(),
                                          [&](const bc::Node& entry) {
                                              return base_model(gets(&entry, "model_name")).rfind(prefix, 0) == 0;
                                          }),
                           collisions->kids.end());
    size_t removed = before - collisions->kids.size();

    std::string stem = prefix;
    while (!stem.empty() && stem.back() == '/')
        stem.pop_back();
    ImpOptions opt;
    opt.collision = true;
    opt.autoSurface = false;
    int written = 0, placed = 0;
    for (auto& [key, scene] : cells) {
        std::string model = stem + "_collision/cell_" + std::to_string(key.first) + "_" + std::to_string(key.second);
        bool one = false;
        imp_write(editor, renderer, scene, model, opt, one);
        if (!one)
            continue;
        written++;
        drop_model(renderer, model);
        bool bullets = place_collision_kind(editor.project, model, "collision"),
             walkers = place_collision_kind(editor.project, model, "walker_collision");
        if (bullets || walkers)
            placed++;
    }
    rebuild(editor, renderer);
    ok = placed > 0;
    char head[400];
    snprintf(head, sizeof head,
             "merged placed collision %s: %zu objects, %zu triangles, %zu entries removed, %d cell models of %.0f m, "
             "%d placed\n",
             prefix.c_str(), objects, triangles, removed, written, cell, placed);
    editor.log.status = head;
    return head;
}

// Objects of a placegroup file marked "merge" give their stand-in collision; the objects are placed without it.
std::string merge_collision(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& prefix,
                            float cell, bool& ok) {
    ok = false;

    std::vector<uint8_t> bytes;
    JVal root;
    if (!file_bytes(file, bytes))
        return "cannot read " + file.u8string();
    std::string json(bytes.begin(), bytes.end());
    const char* at = json.c_str();
    if (!json_parse(at, at + json.size(), root))
        return "not JSON: " + file.u8string();

    std::map<std::pair<int, int>, ImpScene> cells;
    size_t objects = 0, triangles = 0;
    for (auto& group : root["groups"].items) {
        float yaw = (float)group["yaw"].as_double(0), pivot[3];
        for (int axis = 0; axis < 3; axis++)
            pivot[axis] = (float)group["at"][(size_t)axis].as_double(0);
        XMMATRIX turn = XMMatrixRotationY(-yaw);  // must match placegroup
        for (auto& item : group["objects"].items) {
            if (!(item["merge"].type == JVal::BOOL && item["merge"].number != 0))
                continue;
            const MergeMesh& mesh = merge_mesh(editor.vfs, item["model"].text);
            if (mesh.indices.empty())
                continue;
            float offset[3], rotation[3], scale[3];
            for (int axis = 0; axis < 3; axis++) {
                offset[axis] = (float)item["p"][(size_t)axis].as_double(0);
                rotation[axis] = (float)item["r"][(size_t)axis].as_double(0);
                scale[axis] = (float)item["s"][(size_t)axis].as_double(1);
            }
            XMFLOAT3 moved;
            XMStoreFloat3(&moved, XMVector3TransformCoord(XMVectorSet(offset[0], offset[1], offset[2], 0), turn));
            float position[3] = {pivot[0] + moved.x, pivot[1] + moved.y, pivot[2] + moved.z}, turned[3];
            euler_of(rotation_of(rotation) * turn, turned);
            XMMATRIX world = XMMatrixScaling(scale[0], scale[1], scale[2]) * rotation_of(turned) *
                             XMMatrixTranslation(position[0], position[1], position[2]);
            std::pair<int, int> key{(int)floorf(position[0] / cell), (int)floorf(position[2] / cell)};
            ImpScene& scene = cells[key];
            bool rock = model_shelf(item["model"].text).group == "Rocks, rubble, debris";
            if (scene.surf.empty()) {
                scene.surf.resize(2);
                scene.surf[0].name = "game_terrain__04_base_final";
                scene.surf[1].name = "game_terrain__04_base_final_lod";
                scene.surf[0].gameMaterial = "wood_tree";
                scene.surf[0].gameMaterialId = 43;
                scene.surf[1].gameMaterial = "stone";
                scene.surf[1].gameMaterialId = 21;
            }
            ImpSurf& surface = scene.surf[rock ? 1 : 0];
            uint32_t base = (uint32_t)surface.vertices.size();
            for (const XMFLOAT3& point : mesh.vertices) {
                ImpVert vertex{};
                XMFLOAT3 worldPoint;
                XMStoreFloat3(&worldPoint, XMVector3TransformCoord(XMLoadFloat3(&point), world));
                vertex.position[0] = worldPoint.x;
                vertex.position[1] = worldPoint.y;
                vertex.position[2] = worldPoint.z;
                vertex.normal[1] = 1;
                surface.vertices.push_back(vertex);
            }
            for (uint32_t index : mesh.indices)
                surface.indices.push_back(base + index);
            objects++;
            triangles += mesh.indices.size() / 3;
        }
    }

    ImpOptions opt;
    opt.collision = true;
    opt.autoSurface = false;
    int written = 0, placed = 0;
    for (auto& [key, scene] : cells) {
        scene.surf.erase(std::remove_if(scene.surf.begin(), scene.surf.end(),
                                        [](const ImpSurf& surface) { return surface.indices.empty(); }),
                         scene.surf.end());
        std::string model = prefix + "/cell_" + std::to_string(key.first) + "_" + std::to_string(key.second);
        bool one = false;
        imp_write(editor, renderer, scene, model, opt, one);
        if (!one)
            continue;
        written++;
        drop_model(renderer, model);
        if (place_collision_kind(editor.project, model, "collision"))
            placed++;
    }
    rebuild(editor, renderer);
    ok = placed > 0;
    char head[300];
    snprintf(head, sizeof head,
             "merged collision %s: %zu objects, %zu triangles into %d models of %.0f m, %d placed (collision only)\n",
             prefix.c_str(), objects, triangles, written, cell, placed);
    editor.log.status = head;
    return head;
}
