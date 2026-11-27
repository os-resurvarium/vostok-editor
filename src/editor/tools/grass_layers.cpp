#include "tools/grass_layers.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "project/project.h"
#include "render/models.h"
#include "render/scene.h"

// The game draws grass from one "vegetation" object per map; copying a shipped one keeps every field's type.
static std::string grass_template(const Vfs& vfs, const std::string& templatePath, bc::Node& vegetation) {
    std::vector<uint8_t> templateBytes;
    if (!vfs.read(templatePath, templateBytes))
        return "grasslayers: template not found: " + templatePath;
    bc::Node templateRoot = bc::load(templateBytes);
    bc::Node* templateClients = templateRoot.get("client_objects");
    const bc::Node* vegetationTemplate = nullptr;
    if (templateClients)
        for (auto& object : templateClients->kids)
            if (gets(&object, "game_object_type") == "vegetation") {
                vegetationTemplate = &object;
                break;
            }
    if (!vegetationTemplate || !vegetationTemplate->child("layers") ||
        vegetationTemplate->child("layers")->kids.empty())
        return "grasslayers: the template has no vegetation layers";
    vegetation = *vegetationTemplate;
    return "";
}

// Chunks "u32 id, u32 size, data": 0x58 positions (the only one the game reads), 0x59 normals (tilt in the editor).
static std::vector<uint8_t> grass_veg_file(const std::vector<uint8_t>& points) {
    size_t count = points.size() / 24;
    std::vector<uint8_t> veg;
    auto chunk = [&](uint32_t id, size_t offset) {
        uint32_t size = (uint32_t)(count * 12);
        veg.insert(veg.end(), (uint8_t*)&id, (uint8_t*)&id + 4);
        veg.insert(veg.end(), (uint8_t*)&size, (uint8_t*)&size + 4);
        for (size_t clump = 0; clump < count; clump++)
            veg.insert(veg.end(), &points[clump * 24 + offset], &points[clump * 24 + offset + 12]);
    };
    chunk(0x58, 0);
    chunk(0x59, 12);
    return veg;
}

static bc::Node grass_layer(const bc::Node& layerTemplate, const bc::Node& modelTemplate, const JVal& entry,
                            const std::string& file) {
    bc::Node layer = layerTemplate;
    if (bc::Node* field = layer.child("name"))
        field->set_text(entry["name"].text);
    if (bc::Node* field = layer.child("filename"))
        field->set_text(file);
    if (bc::Node* field = layer.child("random_scale"))
        field->set_float((float)entry["random_scale"].as_double(0.2));
    if (bc::Node* field = layer.child("wind_factor"))
        field->set_float((float)entry["wind_factor"].as_double(0.5));
    if (bc::Node* field = layer.child("max_slope"))
        field->val = (uint32_t)entry["max_slope"].as_int(45);
    for (const char* flag : {"visible", "random_dir", "use_face_normal"})
        if (bc::Node* field = layer.child(flag))
            field->val = 1;

    bc::Node* models = layer.child("model_def");
    models->kids.clear();
    for (auto& modelEntry : entry["models"].items) {
        bc::Node model = modelTemplate;
        if (bc::Node* field = model.child("name"))
            field->set_text(modelEntry["name"].text);
        if (bc::Node* field = model.child("probability"))
            field->set_float((float)modelEntry["probability"].as_double(0.5));
        if (bc::Node* field = model.child("scale"))
            field->set_float((float)modelEntry["scale"].as_double(1.0));
        models->kids.push_back(model);
    }
    return layer;
}

std::string grass_layers(const Settings& settings, Project& project, Vfs& vfs, Renderer& renderer,
                         const std::string& descriptionPath) {
    std::vector<uint8_t> bytes;
    JVal root;
    if (!file_bytes(fs::u8path(descriptionPath), bytes))
        return "grasslayers: cannot read " + descriptionPath;
    {
        std::string json(bytes.begin(), bytes.end());
        const char* at = json.c_str();
        if (!json_parse(at, at + json.size(), root))
            return "grasslayers: not JSON";
    }
    bc::Node* clients = list_node(project, L_CLIENT);
    if (!clients)
        return "grasslayers: no project open";

    // The template's first layer and first model are copied for every new one.
    std::string templatePath =
        root["template"].type == JVal::STR ? root["template"].text : "projects/pve_01/v1_maze1/client_project";
    bc::Node vegetation;
    std::string err = grass_template(vfs, templatePath, vegetation);
    if (!err.empty())
        return err;
    const bc::Node layerTemplate = vegetation.child("layers")->kids[0];
    const bc::Node* modelsTemplate = layerTemplate.child("model_def");
    if (!modelsTemplate || modelsTemplate->kids.empty())
        return "grasslayers: the template layer has no models";
    const bc::Node modelTemplate = modelsTemplate->kids[0];

    std::string level = project.name.substr(0, project.name.find('/'));
    bc::Node* layers = vegetation.child("layers");
    layers->kids.clear();
    std::string report;
    size_t total = 0;
    for (auto& entry : root["layers"].items) {
        // 24 bytes per clump: position and normal, 3 floats each.
        std::vector<uint8_t> points;
        if (!file_bytes(fs::u8path(entry["points"].text), points) || points.size() % 24) {
            report += "  layer " + entry["name"].text + ": points file unreadable\n";
            continue;
        }
        size_t count = points.size() / 24;
        std::string file = "vegetation/" + entry["name"].text + ".veg";
        if (!overlay_write(settings, "projects/" + level + "/" + file, grass_veg_file(points))) {
            report += "  layer " + entry["name"].text + ": cannot write " + file + "\n";
            continue;
        }
        layers->kids.push_back(grass_layer(layerTemplate, modelTemplate, entry, file));
        total += count;
        char line[200];
        snprintf(line, sizeof line, "  layer %s: %zu clumps, %zu models\n", entry["name"].text.c_str(), count,
                 entry["models"].items.size());
        report += line;
    }

    begin_command(project, "Grass layers");
    auto& objects = clients->kids;
    objects.erase(
        std::remove_if(objects.begin(), objects.end(),
                       [](const bc::Node& object) { return gets(&object, "game_object_type") == "vegetation"; }),
        objects.end());
    objects.push_back(vegetation);
    load_grass(project, vfs, renderer);
    char head[160];
    snprintf(head, sizeof head, "grasslayers: %zu layers, %zu clumps (template %s)\n", layers->kids.size(), total,
             templatePath.c_str());
    return head + report;
}
