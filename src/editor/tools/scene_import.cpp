#include "tools/scene_import.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "game/sounds.h"
#include "project/edits.h"
#include "project/project.h"
#include "render/models.h"
#include "render/scene.h"

// Must match imp_write: vertices are written as C v, so a node's matrix W becomes C W C^-1.
M4d scene_conversion(const ImpOptions& opt, bool inverse) {
    M4d mirror = M4d::scale(1, 1, -1);
    M4d up;
    // (x, y, z) -> (x, z, -y).
    if (opt.zUp) {
        up.cells[5] = 0;
        up.cells[6] = inverse ? 1 : -1;
        up.cells[9] = inverse ? -1 : 1;
        up.cells[10] = 0;
    }
    if (!inverse)
        return M4d::scale(opt.scale, opt.scale, opt.scale) * up * mirror;
    double back = opt.scale != 0 ? 1.0 / opt.scale : 1.0;
    return mirror * up * M4d::scale(back, back, back);
}

// False when the matrix shears: the game keeps only position, rotation and scale per object.
bool scene_decompose(const M4d& matrix, float position[3], float rotation[3], float scale[3]) {
    double axis[3][3];
    for (int column = 0; column < 3; column++)
        for (int row = 0; row < 3; row++)
            axis[column][row] = matrix.cells[column * 4 + row];
    for (int column = 0; column < 3; column++)
        scale[column] = (float)sqrt(axis[column][0] * axis[column][0] + axis[column][1] * axis[column][1] +
                                    axis[column][2] * axis[column][2]);
    double det = axis[0][0] * (axis[1][1] * axis[2][2] - axis[1][2] * axis[2][1]) -
                 axis[0][1] * (axis[1][0] * axis[2][2] - axis[1][2] * axis[2][0]) +
                 axis[0][2] * (axis[1][0] * axis[2][1] - axis[1][1] * axis[2][0]);
    if (det < 0)
        scale[0] = -scale[0];  // a mirrored node: the game keeps a negative scale

    XMFLOAT3X3 rows{};
    float* out = &rows._11;
    for (int column = 0; column < 3; column++)
        for (int row = 0; row < 3; row++)
            out[column * 3 + row] =
                scale[column] != 0 ? (float)(axis[column][row] / scale[column]) : (column == row ? 1.f : 0.f);
    euler_of(XMLoadFloat3x3(&rows), rotation);
    for (int coord = 0; coord < 3; coord++)
        position[coord] = (float)matrix.cells[12 + coord];

    double worst = 0;
    for (int one = 0; one < 3; one++)
        for (int other = one + 1; other < 3; other++) {
            double dot = 0;
            for (int coord = 0; coord < 3; coord++)
                dot += out[one * 3 + coord] * out[other * 3 + coord];
            worst = std::max(worst, fabs(dot));
        }
    return worst < 0.01;
}

// The ground plate of an empty project, else the view centre.
void scene_default_origin(Editor& editor, Renderer& renderer, float origin[3]) {
    if (bc::Node* list = list_node(editor.project, L_VISUAL))
        for (auto& visual : list->kids) {
            std::string model = gets(&visual, "model_name");
            if (model.rfind("import/", 0) == 0 && model.find("_terrain") != std::string::npos &&
                getv(&visual, "position", origin))
                return;
        }
    XMFLOAT3 view = view_point(editor, renderer);
    origin[0] = view.x;
    origin[1] = view.y;
    origin[2] = view.z;
}

// models: the names written, empty for a mesh that failed.
static int scene_write_models(Editor& editor, Renderer& renderer, SceneDoc& doc, const std::string& name,
                              const ImpOptions& opt, std::vector<std::string>& models, std::string& report,
                              int& failed) {
    std::set<std::string> taken;
    int written = 0;
    for (size_t meshIndex = 0; meshIndex < doc.meshes.size(); meshIndex++) {
        std::string stem = imp_safe(doc.meshNames[meshIndex]);
        std::string candidate = stem;
        for (int suffix = 2; taken.count(candidate); suffix++)
            candidate = stem + "_" + std::to_string(suffix);
        taken.insert(candidate);
        models[meshIndex] = name + "/" + candidate;
        imp_to_engine(doc.meshes[meshIndex]);
        ImpOptions modelOpt = opt;
        for (int lod = 0; lod < 3; lod++)
            if (doc.meshes[meshIndex].lodSwitch[lod] >= 0)
                modelOpt.lodSwitch[lod] = doc.meshes[meshIndex].lodSwitch[lod];
        if (!doc.meshes[meshIndex].collision)
            modelOpt.collision = false;
        // Plants' cut-out leaves never collide; the word must start a name part ("street" is not a tree).
        for (const char* word : {"tree", "bush", "shrub", "plant", "ivy", "branch", "leaves", "hedge"})
            for (size_t at = candidate.find(word); at != std::string::npos; at = candidate.find(word, at + 1))
                if (at == 0 || candidate[at - 1] == '_')
                    modelOpt.collisionSkipAlpha = true;
        bool modelOk = false;
        std::string line = imp_write(editor, renderer, doc.meshes[meshIndex], models[meshIndex], modelOpt, modelOk);
        if (modelOk)
            written++;
        else {
            failed++;
            report += "  " + doc.meshNames[meshIndex] + ": " + line + "\n";
            models[meshIndex].clear();
        }
    }
    return written;
}

static int scene_place_nodes(Editor& editor, Renderer& renderer, const SceneDoc& doc,
                             const std::vector<std::string>& models, const ImpOptions& opt,
                             const SceneOptions& sceneOpt, int& sheared) {
    M4d toEngine = scene_conversion(opt, false);
    M4d fromEngine = scene_conversion(opt, true);
    int placed = 0;
    for (auto& instance : doc.inst) {
        if (models[instance.mesh].empty())
            continue;
        float position[3];
        float rotation[3];
        float scale[3];
        if (!scene_decompose(toEngine * instance.world * fromEngine, position, rotation, scale))
            sheared++;
        for (int coord = 0; coord < 3; coord++)
            position[coord] += sceneOpt.offset[coord];
        if (place_model(editor, renderer, models[instance.mesh], position, opt.collision, rotation, scale, false,
                        false) >= 0)
            placed++;
    }
    return placed;
}

std::string scene_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                         const SceneOptions& sceneOpt, bool place, bool& ok) {
    ok = false;
    std::string ext = file.extension().u8string();
    for (auto& letter : ext)
        letter = (char)tolower((unsigned char)letter);
    if (ext != ".gltf" && ext != ".glb" && ext != ".fbx")
        return "scene import reads glTF 2.0 (.gltf / .glb) and binary FBX";
    if (place && !editor.project.loaded)
        return "open the map the scene goes into first (File > New project makes an empty one)";
    SceneDoc doc;
    ImpScene unused;
    try {
        if (ext == ".fbx")
            fbx_read(file, unused, &doc);
        else
            gltf_read(file, unused, &doc);
    } catch (const std::exception& error) {
        return std::string("import failed: ") + error.what();
    }
    if (!unused.err.empty())
        return "import failed: " + unused.err;
    if (doc.meshes.empty())
        return "the scene has no meshes";

    auto start = std::chrono::steady_clock::now();
    std::map<std::string, std::string> pool;
    ImpOptions opt = sceneOpt.imp;
    opt.materialPool = &pool;
    std::vector<std::string> models(doc.meshes.size());
    std::string report;
    int failed = 0;
    int written = scene_write_models(editor, renderer, doc, name, opt, models, report, failed);
    index_restart(editor.assets);
    int placed = 0;
    int sheared = 0;
    if (place) {
        begin_command(editor.project, "Import scene " + name);
        placed = scene_place_nodes(editor, renderer, doc, models, opt, sceneOpt, sheared);
        rebuild(editor, renderer);
    }

    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    char head[300];
    snprintf(head, sizeof head,
             "scene %s: %d of %d meshes written, %d failed (%d materials), "
             "%d of %d placed at %.1f %.1f %.1f in %.1f s\n",
             name.c_str(), written, (int)doc.meshes.size(), failed, (int)pool.size(), placed, (int)doc.inst.size(),
             sceneOpt.offset[0], sceneOpt.offset[1], sceneOpt.offset[2], seconds);
    if (sheared)
        report += "  " + std::to_string(sheared) +
                  " placements shear (non-uniform scale under a rotation): placed approximately\n";
    if (!unused.note.empty())
        report += "  " + unused.note + "\n";
    ok = written > 0;
    editor.log.status = head;
    return head + report;
}
