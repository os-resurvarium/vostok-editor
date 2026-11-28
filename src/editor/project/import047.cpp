#include "project/import047.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "render/models.h"

void find_047(Editor& editor) {
    editor.imports047.clear();
    if (editor.settings.game047.empty()) {
        editor.log.status = "Meshes from 0.47 needs a 0.47 folder (optional, File > Game folders)";
        return;
    }
    if (!editor.vfs047) {
        editor.vfs047 = std::make_unique<Vfs>();
        std::string err;
        if (!editor.vfs047->open(editor.settings.game047, err)) {
            editor.log.status = "0.47 archives: " + err;
            editor.vfs047.reset();
            return;
        }
    }
    auto slash = editor.project.name.find('/');
    std::string level = editor.project.name.substr(0, slash), variant = editor.project.name.substr(slash + 1);
    std::vector<uint8_t> projectBytes;
    std::string alt =
        "day_" + (variant.find('_') != std::string::npos ? variant.substr(variant.find('_') + 1) : variant);
    if (!editor.vfs047->read("projects/" + level + "/" + variant + "/client_project", projectBytes, false) &&
        !editor.vfs047->read("projects/" + level + "/" + alt + "/client_project", projectBytes, false)) {
        editor.log.status = "0.47 has no project for " + editor.project.name;
        return;
    }
    try {
        editor.project047 = bc::load(projectBytes);
    } catch (...) {
        editor.log.status = "cannot read the 0.47 project";
        return;
    }
    // A 0.47 model counts as present when the 0.69 project has the same model within 1 m.
    bc::Node* old = editor.project047.get("render_visuals");
    bc::Node* mine = list_node(editor.project, L_VISUAL);
    if (!old || !mine)
        return;
    for (int index = 0; index < (int)old->kids.size(); index++) {
        auto& oldObject = old->kids[index];
        std::string model = gets(&oldObject, "model_name");
        float position[3] = {0, 0, 0};
        getv(&oldObject, "position", position);
        bool have = false;
        for (auto& object : mine->kids) {
            float otherPosition[3];
            if (gets(&object, "model_name") != model || !getv(&object, "position", otherPosition))
                continue;
            if ((position[0] - otherPosition[0]) * (position[0] - otherPosition[0]) +
                    (position[1] - otherPosition[1]) * (position[1] - otherPosition[1]) +
                    (position[2] - otherPosition[2]) * (position[2] - otherPosition[2]) <
                1) {
                have = true;
                break;
            }
        }
        if (have)
            continue;
        Import047 entry{index,
                        model,
                        {position[0], position[1], position[2]},
                        editor.vfs.exists("models/" + model + ".model/settings"),
                        false};
        editor.imports047.push_back(entry);
    }
    editor.log.status = std::to_string(editor.imports047.size()) + " meshes of the 0.47 map are missing here";
}
void import_047(Editor& editor, Renderer& renderer) {
    bc::Node* old = editor.project047.get("render_visuals");
    bc::Node* visuals = list_node(editor.project, L_VISUAL);
    if (!old || !visuals || visuals->kids.empty())
        return;
    begin_command(editor.project, "Import 0.47 meshes");
    int count = 0;
    for (auto& entry : editor.imports047) {
        if (!entry.take || !entry.available)
            continue;
        bc::Node newVisual = visuals->kids[0];
        const bc::Node& source = old->kids[entry.index];
        for (const char* key : {"model_name", "position", "rotation", "scale"}) {
            const bc::Node* from = source.child(key);
            bc::Node* to = newVisual.child(key);
            if (from && to && from->kind() == to->kind()) {
                to->data = from->data;
                to->count = from->count;
                to->val = from->val;
            }
        }
        strip_editor_fields(newVisual);
        visuals->kids.push_back(newVisual);
        count++;
    }
    rebuild(editor, renderer);
    find_047(editor);
    editor.log.status = "imported " + std::to_string(count) + " meshes from 0.47 (render only)";
}
