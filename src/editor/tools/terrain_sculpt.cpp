// A stroke moves ALL files of a piece (render LODs and every collision) by world position, so what players see,
// what bullets hit and what players walk on stay together.
// shortcut: assumes ground pieces stand upright (rotated about y only); a tilted piece would move along its own y.
#include "tools/terrain_sculpt.h"
#include "ui/panel_titles.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/model_write.h"
#include "game/sounds.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "ui/ui.h"
static const int T_GROUND = 3;

static bool terr_is_ground(const Terrain& terrain, const std::string& model) {
    return terrain.extra.count(model) ||
           (model.find("terrain") != std::string::npos && model.find("water") == std::string::npos);
}
std::string terr_tag(const Project& project) {
    std::string tag = project.name;
    for (auto& character : tag)
        if (character == '/')
            character = '_';
    return "__" + tag;
}
void drop_model(Renderer& renderer, const std::string& name) {
    auto it = renderer.models.find(name);
    if (it == renderer.models.end())
        return;
    for (auto& surface : it->second->surfaces) {
        release(surface.vertexBuffer);
        release(surface.indexBuffer);
    }
    renderer.models.erase(it);
}
static std::vector<std::string> terr_model_files(const Settings& settings, const Vfs& vfs, const std::string& model) {
    std::set<std::string> out;
    std::string prefix = "models/" + model + ".model/";
    for (auto& [path, entry] : vfs.files)
        if (path.rfind(prefix, 0) == 0)
            out.insert(path);
    for (auto& [path, entry] : vfs.mem)
        if (path.rfind(prefix, 0) == 0)
            out.insert(path);
    std::error_code ec;
    fs::path dir = settings.overlay / fs::u8path(prefix);
    if (fs::exists(dir, ec))
        for (auto& entry : fs::recursive_directory_iterator(dir, ec))
            if (entry.is_regular_file(ec))
                out.insert(prefix + fs::relative(entry.path(), dir, ec).generic_u8string());
    return {out.begin(), out.end()};
}
// A shared model is copied for this map and its objects repointed, so other maps using it keep theirs.
static std::string terr_unique(Editor& editor, const std::string& model) {
    std::string tag = terr_tag(editor.project);
    if (model.size() > tag.size() && model.compare(model.size() - tag.size(), tag.size(), tag) == 0)
        return model;

    std::string own = model + tag, from = "models/" + model + ".model/", to = "models/" + own + ".model/";
    std::vector<uint8_t> fileBytes;
    for (auto& path : terr_model_files(editor.settings, editor.vfs, model))
        if (editor.vfs.read(path, fileBytes)) {
            std::string copyPath = to + path.substr(from.size());
            editor.vfs.mem[copyPath] = fileBytes;
            editor.terrain.dirty.insert(copyPath);
        }

    if (bc::Node* objects = list_node(editor.project, L_VISUAL))
        for (auto& object : objects->kids)
            if (gets(&object, "model_name") == model)
                if (bc::Node* nameNode = object.child("model_name"))
                    nameNode->set_text(own);
    std::string collisionFrom = "resources/models/" + model + ".model/";
    std::string collisionTo = "resources/models/" + own + ".model/";
    for (const char* path : {"collision_objects", "temporary_collision_objects"})
        if (bc::Node* objects = editor.project.root.get(path))
            for (auto& object : objects->kids) {
                std::string modelName = gets(&object, "model_name");
                if (modelName.rfind(collisionFrom, 0) == 0)
                    object.child("model_name")->set_text(collisionTo + modelName.substr(collisionFrom.size()));
            }
    if (editor.terrain.extra.count(model))
        editor.terrain.extra.insert(own);
    editor.project.dirty = true;
    return own;
}
bool terr_parse(Vfs& vfs, const std::string& path, TerrFile& file) {
    auto it = vfs.mem.find(path);
    if (it == vfs.mem.end()) {
        std::vector<uint8_t> fileBytes;
        if (!vfs.read(path, fileBytes))
            return false;
        it = vfs.mem.emplace(path, std::move(fileBytes)).first;
    }
    const std::vector<uint8_t>& data = it->second;
    file = TerrFile{};
    file.path = path;

    // Collision mesh: id 25, byte size, then 3 floats per vertex.
    if (ends_with(path, "/vertices")) {
        if (data.size() < 8 || rd32(data, 0) != 25)
            return false;
        file.vertexOffset = 8;
        file.stride = 12;
        file.vertexCount = rd32(data, 4) / 12;
        return file.vertexCount > 0 && 8 + (size_t)file.vertexCount * 12 <= data.size();
    }
    if (!ends_with(path, "/converted_model"))
        return false;

    // Render surface: chunks of "u32 type, u32 size, data"; 3 = vertices, 4 = indices, 72 bytes = bounds.
    file.render = true;
    size_t offset = 0;
    while (offset + 8 <= data.size()) {
        uint32_t type = rd32(data, offset), sz = rd32(data, offset + 4);
        if (sz > data.size() - offset - 8)
            return false;
        if (type == 3 && sz >= 4) {
            file.vertexCount = rd32(data, offset + 8);
            if (file.vertexCount) {
                file.stride = (sz - 4) / file.vertexCount;
                file.vertexOffset = (uint32_t)offset + 12;
            }
        } else if (type == 4 && sz >= 4) {
            file.indexCount = rd32(data, offset + 8);
            if (file.indexCount) {
                file.indexBytes = (sz - 4) / file.indexCount;
                file.indexOffset = (uint32_t)offset + 12;
            }
        } else if (type == 5)
            return false;
        else if (sz == 72)
            file.boundsOffset = (uint32_t)offset + 8;
        offset += 8 + sz;
    }
    if (!file.vertexCount || file.stride < 28 || !file.indexCount)
        return false;

    // Packed float normals lie between 0 and 1; anything else means the normals are stored as bytes.
    for (uint32_t vertex = 0; vertex < std::min(file.vertexCount, 8u); vertex++) {
        float packed[3];
        memcpy(packed, &data[file.vertexOffset + (size_t)vertex * file.stride + 12], 12);
        for (float value : packed)
            if (!(value >= 0.f && value <= 1.f))
                file.bytes = true;
    }
    return true;
}
void terr_collect(Editor& editor, bool force) {
    if (!force && editor.terrain.collectedFor == editor.project.name && !editor.terrain.pieces.empty())
        return;
    editor.terrain.pieces.clear();
    editor.terrain.collectedFor = editor.project.name;
    bc::Node* objects = list_node(editor.project, L_VISUAL);
    if (!objects)
        return;

    std::set<std::string> done;
    std::vector<std::pair<std::string, int>> todo;
    for (int index = 0; index < (int)objects->kids.size(); index++) {
        std::string model = gets(&objects->kids[index], "model_name");
        if (terr_is_ground(editor.terrain, model) && done.insert(model).second)
            todo.push_back({model, index});
    }
    for (auto& [model, index] : todo) {
        TerrPiece piece;
        piece.model = model;
        XMStoreFloat4x4(&piece.world, world_of(&objects->kids[index]));
        float scale[3] = {1, 1, 1};
        getv(&objects->kids[index], "scale", scale);
        piece.scaleY = fabsf(scale[1]) > 1e-6f ? scale[1] : 1;
        for (auto& path : terr_model_files(editor.settings, editor.vfs, model)) {
            TerrFile file;
            if ((ends_with(path, "/converted_model") || ends_with(path, "/vertices")) &&
                terr_parse(editor.vfs, path, file))
                piece.files.push_back(file);
        }
        if (!piece.files.empty())
            editor.terrain.pieces.push_back(std::move(piece));
    }
}
static void terr_touch(Vfs& vfs, Terrain& terrain, const std::string& path) {
    for (auto& snapshot : terrain.snap)
        if (snapshot.first == path)
            return;
    terrain.snap.push_back({path, vfs.mem[path]});
    terrain.dirty.insert(path);
}
// which: 0 normal, 1 tangent, 2 binormal.
void terr_dir(const TerrFile& file, const uint8_t* vertex, int which, float* out) {
    if (!file.bytes) {
        float packed;
        memcpy(&packed, vertex + 12 + 4 * which, 4);
        unpack_dir(packed, out);
        return;
    }
    // Byte form: z, y, x as 0..255 for -1..1.
    const uint8_t* stored = vertex + 12 + 4 * which;
    float direction[3] = {stored[2] / 127.5f - 1, stored[1] / 127.5f - 1, stored[0] / 127.5f - 1},
          length = sqrtf(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    for (int axis = 0; axis < 3; axis++)
        out[axis] = length > 1e-6f ? direction[axis] / length : 0;
}
void terr_set_dir(const TerrFile& file, uint8_t* vertex, int which, const float* direction) {
    if (!file.bytes) {
        float packed = pack_dir(direction);
        memcpy(vertex + 12 + 4 * which, &packed, 4);
        return;
    }
    uint8_t* stored = vertex + 12 + 4 * which;
    for (int axis = 0; axis < 3; axis++)
        stored[2 - axis] = (uint8_t)std::clamp((int)lroundf((direction[axis] + 1) * 127.5f), 0, 255);
}
static XMFLOAT3 terr_world_point(const std::vector<uint8_t>& data, const TerrFile& file, uint32_t vertex,
                                 FXMMATRIX world) {
    XMFLOAT3 position;
    XMStoreFloat3(&position,
                  XMVector3TransformCoord(
                      XMLoadFloat3((const XMFLOAT3*)&data[file.vertexOffset + (size_t)vertex * file.stride]), world));
    return position;
}
// A copy collects the pieces again, so the search starts over until no shared piece is left under the brush.
static void terr_own_pieces(Editor& editor, Renderer& renderer, XMFLOAT3 center, float radiusSq) {
    for (bool copied = true; copied;) {
        copied = false;
        for (auto& piece : editor.terrain.pieces) {
            XMMATRIX world = XMLoadFloat4x4(&piece.world);
            bool hit = false;
            for (auto& file : piece.files) {
                if (hit)
                    break;
                const std::vector<uint8_t>& data = editor.vfs.mem[file.path];
                for (uint32_t vertex = 0; vertex < file.vertexCount; vertex += 7) {
                    XMFLOAT3 position = terr_world_point(data, file, vertex, world);
                    float dx = position.x - center.x, dz = position.z - center.z;
                    if (dx * dx + dz * dz < radiusSq * 1.5f) {
                        hit = true;
                        break;
                    }
                }
            }
            if (hit) {
                std::string own = terr_unique(editor, piece.model);
                if (own != piece.model) {
                    drop_model(renderer, piece.model);
                    rebuild(editor, renderer);
                    terr_collect(editor, true);
                    copied = true;
                    break;
                }
            }
        }
    }
}
struct TerrSmoothGrid {
    static const int kGridSize = 16;
    float heightSum[kGridSize][kGridSize] = {}, heightCount[kGridSize][kGridSize] = {};
    XMFLOAT3 center{};
    float radius = 0, cell = 0;
};
static void terr_smooth_grid(Editor& editor, TerrSmoothGrid& grid) {
    const int kGridSize = TerrSmoothGrid::kGridSize;
    for (auto& piece : editor.terrain.pieces) {
        XMMATRIX world = XMLoadFloat4x4(&piece.world);
        for (auto& file : piece.files) {
            const std::vector<uint8_t>& data = editor.vfs.mem[file.path];
            for (uint32_t vertex = 0; vertex < file.vertexCount; vertex++) {
                XMFLOAT3 position = terr_world_point(data, file, vertex, world);
                int cellX = (int)floorf((position.x - grid.center.x + grid.radius) / grid.cell),
                    cellZ = (int)floorf((position.z - grid.center.z + grid.radius) / grid.cell);
                if (cellX >= 0 && cellZ >= 0 && cellX < kGridSize && cellZ < kGridSize) {
                    grid.heightSum[cellX][cellZ] += position.y;
                    grid.heightCount[cellX][cellZ] += 1;
                }
            }
        }
    }
}
static float terr_smooth_at(const TerrSmoothGrid& grid, float worldX, float worldZ, float self) {
    const int kGridSize = TerrSmoothGrid::kGridSize;
    float sum = 0, count = 0;
    int cellX = (int)floorf((worldX - grid.center.x + grid.radius) / grid.cell),
        cellZ = (int)floorf((worldZ - grid.center.z + grid.radius) / grid.cell);
    for (int nearX = cellX - 1; nearX <= cellX + 1; nearX++)
        for (int nearZ = cellZ - 1; nearZ <= cellZ + 1; nearZ++)
            if (nearX >= 0 && nearZ >= 0 && nearX < kGridSize && nearZ < kGridSize &&
                grid.heightCount[nearX][nearZ] > 0) {
                sum += grid.heightSum[nearX][nearZ];
                count += grid.heightCount[nearX][nearZ];
            }
    return count > 0 ? sum / count : self;
}
static int terr_move_vertices(Editor& editor, const TerrSmoothGrid& grid, float dt, int tool,
                              std::set<std::string>& touchedModels) {
    XMFLOAT3 center = grid.center;
    float radiusSq = grid.radius * grid.radius;
    int moved = 0;
    for (auto& piece : editor.terrain.pieces) {
        XMMATRIX world = XMLoadFloat4x4(&piece.world);
        for (auto& file : piece.files) {
            if (tool == G_BLEND && !(file.render && file.stride >= 32))
                continue;
            std::vector<uint8_t>* data = &editor.vfs.mem[file.path];
            bool snapped = false;
            for (uint32_t vertex = 0; vertex < file.vertexCount; vertex++) {
                float* localPos = (float*)&(*data)[file.vertexOffset + (size_t)vertex * file.stride];
                XMFLOAT3 position;
                XMStoreFloat3(&position, XMVector3TransformCoord(XMLoadFloat3((const XMFLOAT3*)localPos), world));
                float dx = position.x - center.x, dz = position.z - center.z, distSq = dx * dx + dz * dz;
                if (distSq >= radiusSq)
                    continue;
                float fall = 1 - distSq / radiusSq;
                fall *= fall;
                if (!snapped) {
                    terr_touch(editor.vfs, editor.terrain, file.path);
                    data = &editor.vfs.mem[file.path];
                    localPos = (float*)&(*data)[file.vertexOffset + (size_t)vertex * file.stride];
                    snapped = true;
                }
                if (tool == G_BLEND) {
                    uint8_t* colour = &(*data)[file.vertexOffset + (size_t)vertex * file.stride + 28];
                    float blended = colour[0] + (editor.terrain.blend * 255 - colour[0]) *
                                                    std::min(1.f, fall * editor.terrain.strength * dt * 3);
                    colour[0] = (uint8_t)std::clamp(blended, 0.f, 255.f);
                } else {
                    float dy = tool == G_RAISE   ? editor.terrain.strength * dt * fall
                               : tool == G_LOWER ? -editor.terrain.strength * dt * fall
                               : tool == G_FLATTEN
                                   ? (editor.terrain.target - position.y) *
                                         std::min(1.f, fall * editor.terrain.strength * dt * 2)
                                   : (terr_smooth_at(grid, position.x, position.z, position.y) - position.y) *
                                         std::min(1.f, fall * editor.terrain.strength * dt * 2);
                    localPos[1] += dy / piece.scaleY;
                }
                moved++;
                touchedModels.insert(piece.model);
            }
        }
    }
    return moved;
}
// Rounded to 5 mm so vertices at the same spot share one normal sum.
static std::array<int, 3> terr_normal_key(const XMFLOAT3& position) {
    return std::array<int, 3>{(int)lroundf(position.x * 200), (int)lroundf(position.y * 200),
                              (int)lroundf(position.z * 200)};
}
// The unnormalised face normal weights each triangle by its area.
static void terr_normal_sums(Editor& editor, XMFLOAT3 center, float normalRadiusSq,
                             const std::set<std::string>& touchedModels,
                             std::map<std::array<int, 3>, XMFLOAT3>& normalSums) {
    for (auto& piece : editor.terrain.pieces) {
        if (!touchedModels.count(piece.model))
            continue;
        XMMATRIX world = XMLoadFloat4x4(&piece.world);
        for (auto& file : piece.files) {
            if (!file.render)
                continue;
            const std::vector<uint8_t>& data = editor.vfs.mem[file.path];
            for (uint32_t triangle = 0; triangle + 2 < file.indexCount; triangle += 3) {
                XMFLOAT3 corners[3];
                bool nearBrush = false;
                for (int corner = 0; corner < 3; corner++) {
                    uint32_t index = file.indexBytes == 2
                                         ? *(const uint16_t*)&data[file.indexOffset + (size_t)(triangle + corner) * 2]
                                         : *(const uint32_t*)&data[file.indexOffset + (size_t)(triangle + corner) * 4];
                    if (index >= file.vertexCount) {
                        nearBrush = false;
                        break;
                    }
                    corners[corner] = terr_world_point(data, file, index, world);
                    float dx = corners[corner].x - center.x, dz = corners[corner].z - center.z;
                    if (dx * dx + dz * dz < normalRadiusSq)
                        nearBrush = true;
                }
                if (!nearBrush)
                    continue;
                XMVECTOR first = XMLoadFloat3(&corners[0]),
                         normal = XMVector3Cross(XMLoadFloat3(&corners[1]) - first, XMLoadFloat3(&corners[2]) - first);
                XMFLOAT3 faceNormal;
                XMStoreFloat3(&faceNormal, normal);
                for (int corner = 0; corner < 3; corner++) {
                    XMFLOAT3& sum = normalSums[terr_normal_key(corners[corner])];
                    sum.x += faceNormal.x;
                    sum.y += faceNormal.y;
                    sum.z += faceNormal.z;
                }
            }
        }
    }
}
// Keeps the sides the authored directions face.
static void terr_write_vertex_dirs(const TerrFile& file, uint8_t* vertexBytes, XMVECTOR normal) {
    float oldNormal[3], oldTangent[3], oldBinormal[3];
    terr_dir(file, vertexBytes, 0, oldNormal);
    terr_dir(file, vertexBytes, 1, oldTangent);
    terr_dir(file, vertexBytes, 2, oldBinormal);
    if (XMVectorGetX(XMVector3Dot(normal, XMLoadFloat3((const XMFLOAT3*)oldNormal))) < 0)
        normal = -normal;
    XMVECTOR tangent = XMLoadFloat3((const XMFLOAT3*)oldTangent);
    tangent = XMVector3Normalize(tangent - normal * XMVector3Dot(normal, tangent));
    XMVECTOR binormal = XMVector3Cross(normal, tangent);
    if (XMVectorGetX(XMVector3Dot(binormal, XMLoadFloat3((const XMFLOAT3*)oldBinormal))) < 0)
        binormal = -binormal;
    XMFLOAT3 newNormal, newTangent, newBinormal;
    XMStoreFloat3(&newNormal, normal);
    XMStoreFloat3(&newTangent, tangent);
    XMStoreFloat3(&newBinormal, binormal);
    terr_set_dir(file, vertexBytes, 0, &newNormal.x);
    terr_set_dir(file, vertexBytes, 1, &newTangent.x);
    terr_set_dir(file, vertexBytes, 2, &newBinormal.x);
}
static void terr_write_normals(Editor& editor, XMFLOAT3 center, float radiusSq,
                               const std::set<std::string>& touchedModels,
                               const std::map<std::array<int, 3>, XMFLOAT3>& normalSums) {
    for (auto& piece : editor.terrain.pieces) {
        if (!touchedModels.count(piece.model))
            continue;
        XMMATRIX world = XMLoadFloat4x4(&piece.world), worldInverse = XMMatrixInverse(nullptr, world);
        for (auto& file : piece.files) {
            if (!file.render)
                continue;
            std::vector<uint8_t>& data = editor.vfs.mem[file.path];
            for (uint32_t vertex = 0; vertex < file.vertexCount; vertex++) {
                uint8_t* vertexBytes = &data[file.vertexOffset + (size_t)vertex * file.stride];
                XMFLOAT3 position;
                XMStoreFloat3(&position, XMVector3TransformCoord(XMLoadFloat3((const XMFLOAT3*)vertexBytes), world));
                float dx = position.x - center.x, dz = position.z - center.z;
                if (dx * dx + dz * dz >= radiusSq * 1.3f)
                    continue;
                auto it = normalSums.find(terr_normal_key(position));
                if (it == normalSums.end())
                    continue;
                XMVECTOR normal = XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&it->second), worldInverse));
                if (XMVectorGetX(XMVector3LengthSq(normal)) < 0.5f)
                    continue;
                terr_touch(editor.vfs, editor.terrain, file.path);
                terr_write_vertex_dirs(file, vertexBytes, normal);
            }
        }
    }
}
int terr_apply(Editor& editor, Renderer& renderer, XMFLOAT3 center, float dt, int tool) {
    terr_collect(editor);
    if (editor.terrain.pieces.empty())
        return 0;
    float radius = editor.terrain.radius, radiusSq = radius * radius;
    std::set<std::string> touchedModels;
    terr_own_pieces(editor, renderer, center, radiusSq);
    if (editor.terrain.pieces.empty())
        return 0;

    TerrSmoothGrid grid;
    grid.center = center;
    grid.radius = radius;
    grid.cell = 2 * radius / TerrSmoothGrid::kGridSize;
    if (tool == G_SMOOTH)
        terr_smooth_grid(editor, grid);
    int moved = terr_move_vertices(editor, grid, dt, tool, touchedModels);
    if (!moved)
        return 0;

    if (tool != G_BLEND) {
        std::map<std::array<int, 3>, XMFLOAT3> normalSums;
        terr_normal_sums(editor, center, radiusSq * 1.7f, touchedModels, normalSums);
        terr_write_normals(editor, center, radiusSq, touchedModels, normalSums);
    }

    for (auto& model : touchedModels)
        drop_model(renderer, model);
    for (auto& instance : editor.project.inst)
        if (instance.list == L_VISUAL && touchedModels.count(instance.label))
            build_instance(editor.project, editor.vfs, renderer, instance);
    renderer.shadowDirty = true;
    editor.project.dirty = true;
    return moved;
}
void terr_begin_stroke(Editor& editor, int tool) {
    static const char* const kStrokeName[] = {"Raise ground", "Lower ground", "Smooth ground", "Flatten ground",
                                              "Blend ground"};
    begin_command(editor.project, kStrokeName[tool]);
    editor.terrain.stroke = true;
    editor.terrain.snap.clear();
}
void terr_end_stroke(Editor& editor) {
    add_command_files(editor.project, editor.terrain.snap);
    editor.terrain.snap.clear();
    editor.terrain.stroke = false;
}
static void used_models(const bc::Node& node, std::set<std::string>& models) {
    if (node.name == "model_name")
        models.insert(base_model(node.text()));
    for (const bc::Node& kid : node.kids)
        used_models(kid, models);
}
// Copies left by an undone stroke are not saved: their files leave memory, or wait unwritten while the history
// still uses the copy (a redo brings it back).
static std::set<std::string> unused_copies(const Project& project, Vfs& vfs, Terrain& terrain) {
    std::set<std::string> used, inHistory, waiting;
    used_models(project.root, used);
    for (const Command& command : project.history.commands)
        used_models(command.tree, inHistory);
    std::string tag = terr_tag(project);
    bool dropped = false;
    for (auto it = vfs.mem.begin(); it != vfs.mem.end();) {
        size_t modelEnd = it->first.find(".model/");
        std::string model = it->first.rfind("models/", 0) == 0 && modelEnd != std::string::npos
                                ? it->first.substr(7, modelEnd - 7)
                                : "";
        bool ownCopy = model.size() > tag.size() && model.compare(model.size() - tag.size(), tag.size(), tag) == 0;
        if (!ownCopy || used.count(model)) {
            ++it;
            continue;
        }
        if (inHistory.count(model)) {
            if (terrain.dirty.count(it->first))
                waiting.insert(it->first);
            ++it;
            continue;
        }
        it = vfs.mem.erase(it);
        dropped = true;
    }
    if (dropped)
        terrain.pieces.clear();
    return waiting;
}
int terr_save(Settings& settings, Vfs& vfs, Terrain& terrain, const Project& project) {
    std::set<std::string> waiting = unused_copies(project, vfs, terrain);
    int written = 0;
    for (auto& path : terrain.dirty) {
        auto it = vfs.mem.find(path);
        if (it == vfs.mem.end() || waiting.count(path))
            continue;
        TerrFile file;
        if (ends_with(path, "/converted_model") && terr_parse(vfs, path, file) && file.boundsOffset) {
            float boxMin[3] = {1e30f, 1e30f, 1e30f}, boxMax[3] = {-1e30f, -1e30f, -1e30f};
            for (uint32_t vertex = 0; vertex < file.vertexCount; vertex++) {
                const float* position = (const float*)&it->second[file.vertexOffset + (size_t)vertex * file.stride];
                for (int axis = 0; axis < 3; axis++) {
                    boxMin[axis] = std::min(boxMin[axis], position[axis]);
                    boxMax[axis] = std::max(boxMax[axis], position[axis]);
                }
            }
            memcpy(&it->second[file.boundsOffset], boxMin, 12);
            memcpy(&it->second[file.boundsOffset + 12], boxMax, 12);

            std::string propertiesPath = path.substr(0, path.size() - 15) + "export_properties";
            std::vector<uint8_t> fileBytes;
            if (vfs.read(propertiesPath, fileBytes)) {
                try {
                    bc::Node properties = bc::load(fileBytes);
                    float sphereCenter[3] = {(boxMin[0] + boxMax[0]) / 2, (boxMin[1] + boxMax[1]) / 2,
                                             (boxMin[2] + boxMax[2]) / 2};
                    set_vec3(properties.child("bounding_box"), "min", boxMin);
                    set_vec3(properties.child("bounding_box"), "max", boxMax);
                    set_vec3(properties.child("bounding_sphere"), "center", sphereCenter);
                    if (bc::Node* radiusNode = properties.get("bounding_sphere.radius"))
                        radiusNode->set_float(sqrtf((boxMax[0] - boxMin[0]) * (boxMax[0] - boxMin[0]) +
                                                    (boxMax[1] - boxMin[1]) * (boxMax[1] - boxMin[1]) +
                                                    (boxMax[2] - boxMin[2]) * (boxMax[2] - boxMin[2])) /
                                              2);
                    std::vector<uint8_t> output = bc::dump(properties);
                    vfs.mem[propertiesPath] = output;
                    overlay_write(settings, propertiesPath, output);
                } catch (...) {
                }
            }
        }
        if (overlay_write(settings, path, it->second))
            written++;
    }
    terrain.dirty = waiting;
    return written;
}
void terrain_lines(Editor& editor, Renderer& renderer) {
    if (editor.tools.tool != T_GROUND || !editor.terrain.hitOk)
        return;
    uint32_t colour = rgba(editor.terrain.tool == G_LOWER   ? XMFLOAT3{1, 0.4f, 0.3f}
                           : editor.terrain.tool == G_BLEND ? XMFLOAT3{0.9f, 0.5f, 1}
                                                            : XMFLOAT3{0.4f, 1, 0.5f});
    XMFLOAT3 prev{};
    for (int step = 0; step <= 40; step++) {
        float angle = step * XM_2PI / 40, pointX = editor.terrain.hit.x + cosf(angle) * editor.terrain.radius,
              pointZ = editor.terrain.hit.z + sinf(angle) * editor.terrain.radius;
        Hit ground = ground_below(editor, pointX, pointZ, editor.terrain.hit.y + 60);
        XMFLOAT3 point{pointX, (ground.inst >= 0 ? ground.point.y : editor.terrain.hit.y) + 0.15f, pointZ};
        if (step)
            line(renderer, prev, point, colour);
        prev = point;
    }
    line(renderer, {editor.terrain.hit.x, editor.terrain.hit.y, editor.terrain.hit.z},
         {editor.terrain.hit.x, editor.terrain.hit.y + 1.5f, editor.terrain.hit.z}, colour);
}
bool terrain_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDirection) {
    if (editor.tools.tool != T_GROUND)
        return false;
    ImGuiIO& io = ImGui::GetIO();
    bool overUi = io.WantCaptureMouse;
    editor.terrain.hitOk = false;
    if (overUi && !editor.terrain.stroke)
        return true;
    Hit hit = pick(editor, rayOrigin, rayDirection, -1, -1, true);
    if (hit.inst >= 0) {
        editor.terrain.hit = hit.point;
        editor.terrain.hitOk = true;
    }
    if (io.KeyCtrl && io.MouseWheel != 0)
        editor.terrain.radius = std::clamp(editor.terrain.radius * (io.MouseWheel > 0 ? 1.15f : 0.87f), 0.5f, 100.f);

    int tool = editor.terrain.tool;
    if (io.KeyShift && tool == G_RAISE)
        tool = G_LOWER;
    else if (io.KeyShift && tool == G_LOWER)
        tool = G_RAISE;
    else if (io.KeyShift)
        tool = G_SMOOTH;
    if (!overUi && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && editor.terrain.hitOk) {
        terr_begin_stroke(editor, tool);
        editor.terrain.target = editor.terrain.hit.y;
    }
    if (editor.terrain.stroke && ImGui::IsMouseDown(ImGuiMouseButton_Left) && editor.terrain.hitOk)
        terr_apply(editor, renderer, editor.terrain.hit, std::min(io.DeltaTime, 0.05f), tool);
    if (editor.terrain.stroke && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        terr_end_stroke(editor);
    return true;
}
void ui_ground(Editor& editor, Renderer& renderer, UiState& ui, float top) {
    if (!ui.showGround) {
        if (editor.tools.tool == T_GROUND)
            editor.tools.tool = T_SELECT;
        return;
    }
    ImGui::SetNextWindowPos({340, top + 60}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({theme::px(400), theme::px(420)}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kGroundTitle, &ui.showGround)) {
        ImGui::End();
        return;
    }
    terr_collect(editor);
    size_t verts = 0, files = 0;
    for (auto& piece : editor.terrain.pieces)
        for (auto& file : piece.files) {
            files++;
            if (file.render && file.path.find("/render/lod") == std::string::npos)
                verts += file.vertexCount;
        }
    ImGui::Text("%d ground pieces, %d vertices at full detail, %d files", (int)editor.terrain.pieces.size(), (int)verts,
                (int)files);
    bool on = editor.tools.tool == T_GROUND;
    if (ImGui::Checkbox("sculpt with the mouse", &on))
        editor.tools.tool = on ? T_GROUND : T_SELECT;
    ImGui::RadioButton("Raise", &editor.terrain.tool, G_RAISE);
    ImGui::SameLine();
    ImGui::RadioButton("Lower", &editor.terrain.tool, G_LOWER);
    ImGui::SameLine();
    ImGui::RadioButton("Smooth", &editor.terrain.tool, G_SMOOTH);
    ImGui::SameLine();
    ImGui::RadioButton("Flatten", &editor.terrain.tool, G_FLATTEN);
    ImGui::SameLine();
    ImGui::RadioButton("Blend", &editor.terrain.tool, G_BLEND);
    ImGui::SetNextItemWidth(theme::px(150));
    ImGui::DragFloat("radius (m)", &editor.terrain.radius, 0.1f, 0.5f, 100, "%.1f");
    ImGui::SetNextItemWidth(theme::px(150));
    ImGui::DragFloat(editor.terrain.tool == G_RAISE || editor.terrain.tool == G_LOWER ? "speed (m / s)" : "strength",
                     &editor.terrain.strength, 0.05f, 0.05f, 30, "%.2f");
    if (editor.terrain.tool == G_BLEND) {
        ImGui::SetNextItemWidth(theme::px(150));
        ImGui::SliderFloat("blend toward", &editor.terrain.blend, 0, 1, "%.2f");
        ImGui::TextDisabled("mixes the two textures of *_vc ground materials");
    }
    ImGui::TextWrapped("Hold the left button on the ground. Shift: the opposite (Raise / Lower) or Smooth. Ctrl+wheel: "
                       "radius. Flatten levels to the height where the stroke starts.");
    if (ImGui::Button("Undo (Ctrl+Z)"))
        undo(editor, renderer);
    ImGui::SameLine();
    if (ImGui::Button("Use the selected meshes as ground too")) {
        for (auto& selected : editor.selSet)
            if (selected.list == L_VISUAL)
                editor.terrain.extra.insert(gets(obj(editor.project, L_VISUAL, selected.index), "model_name"));
        terr_collect(editor, true);
    }
    ImGui::TextWrapped("All detail levels and the collision of a piece move together. A piece is copied for this map "
                       "on its first edit (name ends with %s); other maps keep the original. Save writes the files; "
                       "Bake computes the new collision checksum.",
                       terr_tag(editor.project).c_str());
    if (!editor.terrain.dirty.empty()) {
        theme::hazard_bar();
        theme::warning("%d edited files not saved yet", (int)editor.terrain.dirty.size());
    }
    if (!editor.terrain.note.empty())
        ImGui::TextDisabled("%s", editor.terrain.note.c_str());
    ImGui::End();
}
