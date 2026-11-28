// Spawns and bot paths stay so the new map plays at once; registering it in game_maps.options makes the game offer it.
#include "project/new_project.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/imported_model.h"
#include "game/model_write.h"
#include "game/sounds.h"
#include "project/editor_data.h"
#include "project/edits.h"
#include "project/lists.h"
#include "project/project.h"
#include "render/models.h"
#include "render/scene.h"
#include "ui/ui.h"

static const char* const kNewKeep[] = {"everything: a copy of the base map", "ground and buildings", "ground only",
                                       "empty: the far background and a flat ground plate you can sculpt"};

// With the model name, pairs a visual with its collision entries.
static std::string new_place_key(const bc::Node& entry) {
    float position[3] = {0, 0, 0};
    getv(&entry, "position", position);
    char key[96];
    snprintf(key, sizeof key, "@%.2f,%.2f,%.2f", position[0], position[1], position[2]);
    return key;
}

// keep: an index into kNewKeep.
static void new_filter(bc::Node& root, int keep) {
    if (keep == 0)
        return;

    // The level's own models are in "level/<last part of the project name>/".
    std::string level = "level/";
    if (const bc::Node* projectName = root.child("project_name")) {
        std::string text = projectName->text();
        size_t underscore = text.rfind('_');
        level += (underscore == std::string::npos ? text : text.substr(underscore + 1)) + "/";
    }
    auto has = [](const std::string& model, const char* part) {
        return model.find(part) != std::string::npos;
    };
    auto structure = [&](const std::string& model) {
        return (model.rfind("building/", 0) == 0 || model.rfind(level, 0) == 0) && !has(model, "/house_details/");
    };
    // The far background always stays; the terrain unless "empty"; buildings only for "ground and buildings".
    auto stays = [&](const std::string& model) {
        return has(model, "/background/") ||
               (keep != 3 && (has(model, "/terrain/") || (keep == 1 && structure(model))));
    };

    // Visuals; remember the removed ones so their collision goes too.
    std::set<std::string> gone;
    if (bc::Node* visuals = root.get("render_visuals")) {
        std::vector<bc::Node> kept;
        for (auto& entry : visuals->kids) {
            std::string model = gets(&entry, "model_name");
            if (stays(model))
                kept.push_back(entry);
            else
                gone.insert(model + new_place_key(entry));
        }
        visuals->kids = kept;
    }
    if (bc::Node* collisions = root.get("collision_objects")) {
        std::vector<bc::Node> kept;
        if (keep != 3)
            for (auto& entry : collisions->kids)
                if (!gone.count(base_model(gets(&entry, "model_name")) + new_place_key(entry)))
                    kept.push_back(entry);
        collisions->kids = kept;
    }

    // Client objects: atmosphere, sound, winner points and layer-0 probes stay; grass and radiation unless "empty".
    if (bc::Node* clients = root.get("client_objects")) {
        std::vector<bc::Node> kept;
        for (auto& entry : clients->kids) {
            std::string type = gets(&entry, "game_object_type"), full = gets(&entry, "full_name");
            bool keepIt = false;
            if (type == "environment" || type == "sound_environment" || type == "volume_fog" ||
                type == "object_sound" || type == "winner_point")
                keepIt = true;
            else if (type == "vegetation")
                keepIt = keep != 3;
            else if (type == "primitive_geometry")
                keepIt = full.rfind("sounds/", 0) == 0;
            else if (type == "environment_probe") {
                const bc::Node* layer = entry.child("layer");
                keepIt = !layer || layer->val == 0;
            } else if (type == "collision_geometry")
                keepIt = keep != 3 && full.rfind("logic/radiation", 0) == 0;
            if (keepIt)
                kept.push_back(entry);
        }
        clients->kids = kept;
    }

    // Server objects: logic, spawns and bot paths stay; of the damage zones only radiation (unless "empty").
    if (bc::Node* servers = root.get("server_objects"))
        for (auto& list : servers->kids) {
            if (list.kind() != bc::ARRAY || list.name == "logic_objects" || list.name == "respawn_points" ||
                list.name == "patrol_graphs")
                continue;
            if (list.name == "damage_zones") {
                std::vector<bc::Node> kept;
                if (keep != 3)
                    for (auto& entry : list.kids)
                        if (gets(&entry, "full_name").rfind("logic/radiation", 0) == 0)
                            kept.push_back(entry);
                list.kids = kept;
            } else
                list.kids.clear();
        }
}

static bool new_plate_model(Editor& editor, Renderer& renderer, const std::string& model, float size,
                            std::string& report) {
    ImpScene scene;
    ImpSurf surface;
    surface.name = "ground";
    float step = std::max(2.f, size / 200.f);
    int cells = (int)ceilf(size / step);
    float half = cells * step / 2;
    for (int row = 0; row <= cells; row++)
        for (int column = 0; column <= cells; column++) {
            ImpVert vertex{};
            vertex.position[0] = -half + column * step;
            vertex.position[2] = -half + row * step;
            vertex.normal[1] = 1;
            vertex.uv[0] = vertex.position[0] / 8;
            vertex.uv[1] = vertex.position[2] / 8;
            surface.vertices.push_back(vertex);
        }
    for (int row = 0; row < cells; row++)
        for (int column = 0; column < cells; column++) {
            uint32_t here = row * (cells + 1) + column, right = here + 1, below = here + cells + 1,
                     belowRight = below + 1;
            surface.indices.insert(surface.indices.end(), {here, below, belowRight, here, belowRight, right});
        }

    // 512 x 512 TGA: uncompressed (2), 32-bit, top-left origin (0x28).
    const int side = 512;
    std::vector<uint8_t> tga(18 + side * side * 4, 0);
    tga[2] = 2;
    tga[12] = side & 255;
    tga[13] = side >> 8;
    tga[14] = side & 255;
    tga[15] = side >> 8;
    tga[16] = 32;
    tga[17] = 0x28;
    uint32_t seed = 12345;
    for (int pixelRow = 0; pixelRow < side; pixelRow++)
        for (int pixelColumn = 0; pixelColumn < side; pixelColumn++) {
            seed = seed * 1664525u + 1013904223u;
            float shade = 0.88f + 0.12f * ((seed >> 8) & 255) / 255.f -
                          ((pixelColumn % 64) < 2 || (pixelRow % 64) < 2 ? 0.1f : 0.f);
            uint8_t* pixel = &tga[18 + ((size_t)pixelRow * side + pixelColumn) * 4];
            pixel[0] = (uint8_t)(62 * shade);
            pixel[1] = (uint8_t)(92 * shade);
            pixel[2] = (uint8_t)(84 * shade);
            pixel[3] = 255;
        }
    scene.embedded.push_back(tga);
    surface.albedo = "#0";  // the first embedded image
    scene.surf.push_back(surface);

    ImpOptions opt;
    opt.collision = true;
    opt.gameMaterial = "ground";
    opt.gameMaterialId = 9;
    opt.maxTexture = 512;
    bool ok = false;
    report += imp_write(editor, renderer, scene, model, opt, ok);
    return ok;
}

static bc::Node* new_append(bc::Node* list, const bc::Node& tmpl, const std::string& model, const float position[3]) {
    if (!list)
        return nullptr;
    bc::Node entry = tmpl;
    fresh_guid(entry);
    strip_editor_fields(entry);
    float zero[3] = {0, 0, 0}, one[3] = {1, 1, 1};
    if (bc::Node* modelName = entry.child("model_name"))
        modelName->set_text(model);
    setv(&entry, "position", position);
    setv(&entry, "rotation", zero);
    setv(&entry, "scale", one);
    list->kids.push_back(entry);
    return &list->kids.back();
}

// Taken before filtering, which may remove them.
struct NewTemplates {
    bc::Node visual, collision, walker;
    bool haveVisual = false, haveCollision = false, haveWalker = false;
};

static void new_templates(bc::Node& root, NewTemplates& templates) {
    if (bc::Node* visuals = root.get("render_visuals"))
        if (!visuals->kids.empty()) {
            templates.visual = visuals->kids[0];
            templates.haveVisual = true;
        }
    if (bc::Node* collisions = root.get("collision_objects"))
        for (auto& entry : collisions->kids) {
            std::string model = gets(&entry, "model_name");
            if (!templates.haveCollision && ends_with(model, ".model/collision")) {
                templates.collision = entry;
                templates.haveCollision = true;
            }
            if (!templates.haveWalker && ends_with(model, ".model/walker_collision")) {
                templates.walker = entry;
                templates.haveWalker = true;
            }
        }
}

static bool new_empty_plate(Editor& editor, Renderer& renderer, bc::Node& root, const NewTemplates& templates,
                            const std::string& model, float plate, std::string& report, std::string& failure) {
    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f}, sumY = 0;
    int spawns = 0;
    bc::Node* respawns = root.get("server_objects.respawn_points");
    if (respawns)
        for (auto& spawn : respawns->kids) {
            float position[3];
            if (getv(&spawn, "position", position)) {
                for (int axis = 0; axis < 3; axis++) {
                    low[axis] = std::min(low[axis], position[axis]);
                    high[axis] = std::max(high[axis], position[axis]);
                }
                sumY += position[1];
                spawns++;
            }
        }
    float centre[3] = {0, 0, 0};
    if (spawns) {
        centre[0] = (low[0] + high[0]) / 2;
        centre[1] = sumY / spawns;
        centre[2] = (low[2] + high[2]) / 2;
        plate = std::max(plate, std::max(high[0] - low[0], high[2] - low[2]) + 80);
    } else if (bc::Node* cam = root.child("camera")) {
        float position[3];
        if (getv(cam, "position", position)) {
            centre[0] = position[0];
            centre[2] = position[2];
        }
    }
    if (!new_plate_model(editor, renderer, model, plate, report)) {
        failure = report + "the ground plate could not be made";
        return false;
    }
    new_append(root.get("render_visuals"), templates.visual, model, centre);
    if (templates.haveCollision)
        new_append(root.get("collision_objects"), templates.collision, "resources/models/" + model + ".model/collision",
                   centre);
    if (templates.haveWalker)
        new_append(root.get("collision_objects"), templates.walker,
                   "resources/models/" + model + ".model/walker_collision", centre);
    if (respawns)
        for (auto& spawn : respawns->kids) {
            float position[3];
            if (getv(&spawn, "position", position)) {
                position[1] = centre[1] + 0.05f;
                setv(&spawn, "position", position);
            }
        }
    if (bc::Node* cam = root.child("camera")) {
        float position[3] = {centre[0], centre[1] + 40, centre[2] - 60};
        setv(cam, "position", position);
    }
    char line[200];
    snprintf(line, sizeof line, "ground plate %s: %.0f x %.0f m at height %.1f, %d spawns moved onto it\n",
             model.c_str(), plate, plate, centre[1], spawns);
    report += line;
    return true;
}

static void new_register_map(const Editor& editor, const std::string& entry) {
    std::vector<uint8_t> mapsBytes;
    if (!editor.vfs.read("gameplay/game_maps.options", mapsBytes))
        return;
    bc::Node maps = bc::load(mapsBytes);
    bc::Node* list = maps.child("game_maps");
    if (list && !list->kids.empty() &&
        std::none_of(list->kids.begin(), list->kids.end(),
                     [&](const bc::Node& mapEntry) { return gets(&mapEntry, "config_name") == entry; })) {
        bc::Node newEntry = list->kids[0];
        if (bc::Node* configName = newEntry.child("config_name"))
            configName->set_text(entry);
        list->kids.push_back(newEntry);
        overlay_write(editor.settings, "gameplay/game_maps.options", bc::dump(maps));
    }
}

static bool new_write(const Editor& editor, const bc::Node& root, const std::string& base, const std::string& variant,
                      std::string& report, std::string& failure) {
    size_t slash = base.find('/');
    std::string level = base.substr(0, slash), baseVariant = base.substr(slash + 1), name = level + "/" + variant;
    try {
        if (!overlay_write(editor.settings, "projects/" + name + "/client_project", bc::dump(root))) {
            failure = "cannot write into the overlay folder";
            return false;
        }
        std::vector<uint8_t> modeBytes;
        if (editor.vfs.read("gameplay/game_modes/" + level + "_" + baseVariant + ".options", modeBytes)) {
            bc::Node mode = bc::load(modeBytes);
            if (bc::Node* mapName = mode.get("mode.match_making_params.map_name"))
                mapName->set_text(name);
            overlay_write(editor.settings, "gameplay/game_modes/" + level + "_" + variant + ".options", bc::dump(mode));
            new_register_map(editor, level + "_" + variant + ".options");
            report += "game mode copied from " + base + " and the map registered as " + level + "_" + variant + "\n";
        } else
            report +=
                "no game mode file for " + base + ": the map opens in the editor but the game will not offer it\n";
    } catch (std::exception& error) {
        failure = report + "writing failed: " + error.what();
        return false;
    }
    return true;
}

std::string new_project(Editor& editor, Renderer& renderer, const std::string& base, const std::string& variant,
                        int keep, float plate, bool& ok) {
    ok = false;

    size_t slash = base.find('/');
    if (slash == std::string::npos)
        return "choose a base map";
    std::string level = base.substr(0, slash), name = level + "/" + variant;
    if (variant.empty())
        return "give the new map a name";
    if (editor.vfs.exists("projects/" + name + "/client_project"))
        return "a map " + name + " exists already: choose another name";
    std::vector<uint8_t> fileBytes;
    bc::Node root;
    if (!editor.vfs.read("projects/" + base + "/client_project", fileBytes))
        return "cannot read " + base;
    try {
        root = bc::load(fileBytes);
    } catch (std::exception& error) {
        return std::string("cannot read ") + base + ": " + error.what();
    }

    NewTemplates templates;
    new_templates(root, templates);
    new_filter(root, keep);
    std::string report = name + ": made from " + base + " (" + kNewKeep[keep] + ")\n", failure;
    if (keep == 3) {
        if (!templates.haveVisual)
            return base + " has no mesh to start from";
        std::string model = "import/" + level + "_" + variant + "_terrain";
        if (!new_empty_plate(editor, renderer, root, templates, model, plate, report, failure))
            return failure;
    }
    if (!new_write(editor, root, base, variant, report, failure))
        return failure;
    ok = true;
    return report;
}

void new_open(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name) {
    scan_lists(editor);
    if (open_project(editor, renderer, name)) {
        ui.showOpen = false;
        editor.log.status = "new map " + name + " (save as you go; bake to play it)";
    }
}

static std::string new_variant_clean(std::string typed) {
    std::string out;
    for (char character : typed) {
        character = (char)tolower((unsigned char)character);
        if ((character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_')
            out += character;
        else if (character == ' ' || character == '-')
            out += '_';
    }
    return out;
}

static const char* const kNewMapTitle = "New map###New project";

static void show_new_project(Editor& editor, UiState& ui) {
    scan_lists(editor);
    ui.showNew = true;
    ui.newFront = true;
    ui.newReport.clear();
    if (ui.newBase.empty() && editor.project.loaded)
        ui.newBase = editor.project.name;
}
// Asked before the dialog opens: Create then replaces the open map.
void request_new_project(Editor& editor, UiState& ui) {
    confirm_unsaved(editor, ui, "create a new map", [&editor, &ui] { show_new_project(editor, ui); });
}

void ui_new_project(Editor& editor, Renderer& renderer, UiState& ui, float windowWidth, float top) {
    if (!ui.showNew || editor.settings.wsOpen < 0)
        return;
    if (ui.newFront) {
        ImGui::OpenPopup(kNewMapTitle);
        ui.newFront = false;
    }
    ImGui::SetNextWindowPos({windowWidth / 2, top + theme::px(70)}, ImGuiCond_Appearing, {0.5f, 0});
    ImGui::SetNextWindowSize({theme::px(660), theme::px(0)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kNewMapTitle, &ui.showNew, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::PushTextWrapPos(theme::px(640));  // pixels at 100 %, as the window's width
    ImGui::TextWrapped("A new map lives in the folder of an existing level (its terrain, sky, sounds and loading "
                       "screen come from there). Choose the map to start from and how much of it to keep. Spawns and "
                       "bot paths of the base map stay, so the new map can be played at once.");

    ImGui::InputText("filter##new", &ui.newFilter);
    if (ImGui::BeginListBox("##newbase", ImVec2(-1, theme::px(160)))) {
        for (auto& project : editor.projects) {
            if (!ui.newFilter.empty() && project.find(ui.newFilter) == std::string::npos)
                continue;
            if (ImGui::Selectable(project.c_str(), ui.newBase == project))
                ui.newBase = project;
        }
        ImGui::EndListBox();
    }

    std::string level = ui.newBase.substr(0, ui.newBase.find('/'));
    ImGui::Text("base map: %s", ui.newBase.empty() ? "(choose one)" : ui.newBase.c_str());
    ImGui::SetNextItemWidth(theme::px(260));
    if (ImGui::InputText("name of the new map", &ui.newVariant))
        ui.newVariant = new_variant_clean(ui.newVariant);
    ImGui::SameLine();
    ImGui::TextDisabled("-> %s/%s", level.c_str(), ui.newVariant.c_str());
    for (int option = 0; option < 4; option++)
        if (ImGui::RadioButton(kNewKeep[option], ui.newKeep == option))
            ui.newKeep = option;
    if (ui.newKeep == 3) {
        ImGui::SetNextItemWidth(theme::px(200));
        ImGui::SliderFloat("ground plate size", &ui.newPlate, 100, 800, "%.0f m");
        ImGui::SameLine();
        ImGui::TextDisabled("(grows to cover every spawn)");
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(ui.newBase.empty() || ui.newVariant.empty());
    bool create = ImGui::Button("Create and open");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel##new"))
        ui.showNew = false;
    if (create) {
        bool ok = false;
        ui.newReport = new_project(editor, renderer, ui.newBase, ui.newVariant, ui.newKeep, ui.newPlate, ok);
        logln(editor.log, "> new map " + level + "/" + ui.newVariant + "\n" + ui.newReport);
        if (ok) {
            ui.showNew = false;
            new_open(editor, renderer, ui, level + "/" + ui.newVariant);
        } else
            editor.log.status = "new map not created: the dialog says why";
    }
    if (!ui.newReport.empty())
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "%s", ui.newReport.c_str());
    ImGui::PopTextWrapPos();
    if (!ui.showNew)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}
