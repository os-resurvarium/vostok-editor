// Headless mode --shot: offscreen pictures for checks.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "game/anomalies.h"
#include "game/model_read.h"
#include "project/bake.h"
#include "project/decals.h"
#include "project/edits.h"
#include "project/lists.h"
#include "project/new_project.h"
#include "project/pipeline.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/atmosphere.h"
#include "render/capture.h"
#include "render/device.h"
#include "render/gameview.h"
#include "render/models.h"
#include "render/probe_bake.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "tools/asset_import.h"
#include "tools/edit_tools.h"
#include "tools/grass_layers.h"
#include "tools/merge_collision.h"
#include "tools/picking.h"
#include "tools/scene_import.h"
#include "tools/terrain_import.h"
#include "tools/terrain_paint.h"
#include "tools/terrain_sculpt.h"
#include "tools/vegetation_import.h"
#include "tools/viewport.h"
#include "ui/ui.h"

static constexpr UINT kShotWidth = 1280;
static constexpr UINT kShotHeight = 720;

static void write_text(const fs::path& path, const std::string& text) {
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (file) {
        fwrite(text.data(), 1, text.size(), file);
        fclose(file);
    }
}

void start_offscreen_ui(Editor& editor, const Renderer& renderer, UiState& ui, float scale) {
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    theme::setup(ui.theme, editor.settings.exeDir, editor.settings.settingsDir, scale, editor.log, renderer.dev);
    ui.theme.still = true;  // pictures repeat: no moving band
    ImGui_ImplWin32_Init(renderer.window);
    ImGui_ImplDX11_Init(renderer.dev, renderer.ctx);
}

// Three frames let self-sizing windows settle; the caller draws the last one.
void draw_ui_frames(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, int frames,
                    bool viewport) {
    for (int frame = 0; frame < frames; frame++) {
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::GetIO().DisplaySize = ImVec2((float)width, (float)height);
        ImGui::NewFrame();
        if (viewport)
            viewport_input(editor, renderer, 0);  // no time passes: the camera stays where it is
        draw_ui(editor, renderer, ui);
        ImGui::Render();
    }
}

// The offscreen window never has the real mouse or keyboard, so these events are ImGui's only input. A key is down
// for this frame only.
void draw_ui_input_frame(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height, ImVec2 position,
                         bool buttonDown, bool viewport, ImGuiKey key) {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)width, (float)height);
    io.AddMousePosEvent(position.x, position.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, buttonDown);
    if (key != ImGuiKey_None)
        io.AddKeyEvent(key, true);
    ImGui::NewFrame();
    if (viewport)
        viewport_input(editor, renderer, 0);
    draw_ui(editor, renderer, ui);
    ImGui::Render();
    if (key != ImGuiKey_None)
        io.AddKeyEvent(key, false);  // released at the next frame
}

// A click is a press frame and a release frame; the frames after each step let menus open and hovers show.
static void play_mouse(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height,
                       const std::vector<CliArgs::MouseStep>& steps, bool viewport) {
    for (const CliArgs::MouseStep& step : steps) {
        ImVec2 position(step.x, step.y);
        draw_ui_input_frame(editor, renderer, ui, width, height, position, step.click, viewport);
        draw_ui_input_frame(editor, renderer, ui, width, height, position, false, viewport);
        draw_ui_frames(editor, renderer, ui, width, height, 2, viewport);
    }
}

// Waits (a minute at most) until the index and the first asset's thumbnails, preview and uses are done,
// so the picture is the same in every run.
static void settle_browser(Editor& editor, Renderer& renderer, UiState& ui, UINT width, UINT height) {
    auto started = std::chrono::steady_clock::now();
    bool picked = false;
    while (std::chrono::steady_clock::now() - started < std::chrono::minutes(1)) {
        draw_ui_frames(editor, renderer, ui, width, height, 1);
        if (!picked && editor.assets.stage == IX_DONE && !ui.browser.rows.empty()) {
            ui.browser.selected[ui.browser.tab] = ui.browser.rows[0];
            picked = true;
        } else if (picked && browser_settled(editor, renderer, ui.browser))
            break;
    }
}

// --shot - <out.bmp>: the startup prompt alone (with --settings <file>).
int cli_shot_prompt(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    auto& out = args.out;
    if (!load_settings(editor.settings))
        first_run_defaults(editor.settings);
    ui.showWorkspaces = true;
    start_offscreen_ui(editor, renderer, ui);
    draw_ui_frames(editor, renderer, ui, kShotWidth, kShotHeight);
    write_ui_picture(renderer, out, kShotWidth, kShotHeight);
    return 0;
}
void write_ui_picture(Renderer& renderer, const fs::path& out, UINT width, UINT height) {
    write_bmp_pixels(out, read_ui_picture(renderer, width, height), width, height);
}
std::vector<uint8_t> read_ui_picture(Renderer& renderer, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC textureDesc{
        width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D* renderTarget = nullptr;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &renderTarget);
    ID3D11RenderTargetView* rtv = nullptr;
    renderer.dev->CreateRenderTargetView(renderTarget, nullptr, &rtv);
    ImVec4 background = theme::vec(theme::BG_BASE);
    float clearColor[4] = {background.x, background.y, background.z, 1};
    renderer.ctx->ClearRenderTargetView(rtv, clearColor);
    renderer.ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    std::vector<uint8_t> pixels = read_rgba(renderer, renderTarget, width, height);
    release(rtv);
    release(renderTarget);
    return pixels;
}

struct DoLine {
    const std::string& text;
    const std::string& op;
    std::istringstream& in;
};

// raise / lower x z radius metres: one ground stroke, applied in 5 cm steps.
static void do_ground_stroke(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    float centerX, centerZ, radius, metres;
    line.in >> centerX >> centerZ >> radius >> metres;
    Hit ground = ground_below(editor, centerX, centerZ, 500);
    editor.terrain.radius = radius;
    editor.terrain.strength = 1;
    int moved = 0;
    int tool = line.op == "raise" ? G_RAISE : G_LOWER;
    terr_begin_stroke(editor, tool);
    for (float raised = 0; raised < metres; raised += 0.05f)
        moved = terr_apply(editor, renderer, {centerX, ground.inst >= 0 ? ground.point.y : 0, centerZ},
                           std::min(0.05f, metres - raised), tool);
    terr_end_stroke(editor);
    logln(editor.log, line.text + ": " + std::to_string(moved) + " vertices per step");
}

// place model x z [scale]: one model on the ground.
static void do_place(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string name;
    float posX, posZ, uniformScale = 1;
    line.in >> name >> posX >> posZ;
    line.in >> uniformScale;
    Hit ground = ground_below(editor, posX, posZ, 500);
    float position[3] = {posX, ground.inst >= 0 ? ground.point.y : 0, posZ},
          scales[3] = {uniformScale, uniformScale, uniformScale};
    int placedIndex = place_model(editor, renderer, name, position, true, nullptr, scales);
    logln(editor.log, line.text + ": mesh " + std::to_string(placedIndex) + " at y " + std::to_string(position[1]));
}

// decal material x z: a decal on the surface below the point, one command as a drop.
static void do_decal(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string material;
    float posX = 0, posZ = 0;
    line.in >> material >> posX >> posZ;
    Hit ground = ground_below(editor, posX, posZ, 500);
    int index = ground.inst < 0 ? -1
                                : place_decal(editor, renderer, material, ground.point, ground.normal, 0,
                                              "Place decal " + material);
    logln(editor.log, line.text + ": decal " + std::to_string(index));
}

// set LIST INDEX key=value (LIST: 0 meshes ... 4 damage zones), env key=value: one property (set_field).
static void do_set_property(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    int list = -1, index = 0;
    std::string keyValue;
    if (line.op == "set")
        line.in >> list >> index;
    line.in >> keyValue;
    size_t eq = keyValue.find('=');
    bool ok = eq != std::string::npos &&
              set_property(editor, renderer, list, index, keyValue.substr(0, eq), keyValue.substr(eq + 1));
    logln(editor.log, line.text + (ok ? ": done" : ": no such object or no key=value"));
}

static void do_undo_redo(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    if (line.op == "undo")
        undo(editor, renderer);
    else
        redo(editor, renderer);
    logln(editor.log, line.text + ": " + std::to_string(editor.project.history.done) + " commands applied");
}

static void do_save(Editor& editor, Renderer&, UiState&, const DoLine&) {
    bool ok = save_project(editor);
    logln(editor.log, std::string("save: ") + (ok ? editor.log.status : "FAILED (" + editor.log.status + ")"));
}

// erodemap in side cell droplets seed out: erodes a side x side float32 heightmap file.
static void do_erodemap(Editor& editor, Renderer&, UiState&, const DoLine& line) {
    std::string in, out;
    int side = 0, droplets = 0, seed = 1;
    float cell = 1;
    line.in >> in >> side >> cell >> droplets >> seed >> out;
    std::vector<uint8_t> bytes;
    std::vector<float> heights((size_t)side * side), sediment;
    if (side > 2 && file_bytes(fs::u8path(in), bytes) && bytes.size() == heights.size() * 4) {
        memcpy(heights.data(), bytes.data(), bytes.size());
        paint_erode(heights, side, side, cell, droplets, seed, sediment);
        std::ofstream file(fs::u8path(out), std::ios::binary);
        file.write((const char*)heights.data(), heights.size() * 4);
        file.write((const char*)sediment.data(), sediment.size() * 4);
        logln(editor.log, line.text + ": done");
    } else
        logln(editor.log, line.text + ": the input must be side x side float32 heights");
}

// grasslayers file: the engine grass layers.
static void do_grass_layers(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file;
    line.in >> file;
    logln(editor.log, grass_layers(editor.settings, editor.project, editor.vfs, renderer, file));
}

static int delete_group_models(Editor& editor, Renderer& renderer,
                               const std::map<std::string, std::vector<XMFLOAT3>>& wanted) {
    std::vector<Sel> found;
    if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int visualIndex = 0; visualIndex < (int)visuals->kids.size(); visualIndex++) {
            auto hit = wanted.find(gets(&visuals->kids[visualIndex], "model_name"));
            if (hit == wanted.end())
                continue;
            float at[3];
            if (!getv(&visuals->kids[visualIndex], "position", at))
                continue;
            for (auto& wantedPosition : hit->second)
                if (fabsf(wantedPosition.x - at[0]) < 0.02f && fabsf(wantedPosition.y - at[1]) < 0.02f &&
                    fabsf(wantedPosition.z - at[2]) < 0.02f) {
                    found.push_back({L_VISUAL, visualIndex});
                    break;
                }
        }
    if (!found.empty())
        delete_objects(editor, renderer, found);
    return (int)found.size();
}

// placegroup / deletegroups file: places or deletes the models of a JSON groups file.
static void do_groups(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file;
    line.in >> file;
    std::vector<uint8_t> bytes;
    JVal root;
    int placed = 0, missing = 0;
    if (file_bytes(fs::u8path(file), bytes)) {
        std::string json(bytes.begin(), bytes.end());
        const char* at = json.c_str();
        json_parse(at, at + json.size(), root);
    }
    bool remove = line.op == "deletegroups";
    // deletegroups: model -> the positions placegroup gave it.
    std::map<std::string, std::vector<XMFLOAT3>> wanted;
    begin_command(editor.project, remove ? "Delete groups" : "Place groups");
    for (auto& group : root["groups"].items) {
        float yaw = (float)group["yaw"].as_double(0), pivot[3];
        for (int axis = 0; axis < 3; axis++)
            pivot[axis] = (float)group["at"][(size_t)axis].as_double(0);
        // The same sense as an object's own rotation (rotation_of).
        XMMATRIX turn = XMMatrixRotationY(-yaw);
        for (auto& item : group["objects"].items) {
            std::string name = item["model"].text;
            float offset[3], rotation[3], scale[3];
            for (int axis = 0; axis < 3; axis++) {
                offset[axis] = (float)item["p"][(size_t)axis].as_double(0);
                rotation[axis] = (float)item["r"][(size_t)axis].as_double(0);
                scale[axis] = (float)item["s"][(size_t)axis].as_double(1);
            }
            XMFLOAT3 moved;
            XMStoreFloat3(&moved, XMVector3TransformCoord(XMVectorSet(offset[0], offset[1], offset[2], 0), turn));
            float position[3] = {pivot[0] + moved.x, pivot[1] + moved.y, pivot[2] + moved.z};
            if (remove) {
                wanted[name].push_back({position[0], position[1], position[2]});
                continue;
            }
            if (!editor.vfs.exists("models/" + name + ".model/settings")) {
                missing++;
                continue;
            }
            float turned[3];
            euler_of(rotation_of(rotation) * turn, turned);
            bool collide = item["collision"].type != JVal::BOOL || item["collision"].number != 0;
            editor.placeNoWalker = item["walker"].type == JVal::BOOL && item["walker"].number == 0;
            if (place_model(editor, renderer, name, position, collide, turned, scale, false, false) >= 0)
                placed++;
            editor.placeNoWalker = false;
        }
    }
    if (remove)
        placed = delete_group_models(editor, renderer, wanted);
    rebuild(editor, renderer);
    editor.project.dirty = true;
    logln(editor.log, line.text + ": " + std::to_string(placed) + (remove ? " deleted" : " placed") +
                          (missing ? ", " + std::to_string(missing) + " models missing" : ""));
}

// modelfilter text: the Models tab with this search.
static void do_model_filter(Editor& editor, Renderer&, UiState& ui, const DoLine& line) {
    std::string text;
    line.in >> text;
    ui.browser.tab = A_MODEL;
    ui.browser.search = text;
    logln(editor.log, line.text);
}

// mergecollision file prefix [cell]: merges a collision file into cells; a re-run replaces the last merge.
static void do_merge_collision(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, prefix;
    float cell = 64;
    line.in >> file >> prefix >> cell;
    bool ok = false;
    begin_command(editor.project, "Merge collision");
    if (bc::Node* list = list_node(editor.project, L_COLLISION)) {
        size_t before = list->kids.size();
        list->kids.erase(std::remove_if(list->kids.begin(), list->kids.end(),
                                        [&](const bc::Node& entry) {
                                            return gets(&entry, "model_name").find(prefix + "/cell_") !=
                                                   std::string::npos;
                                        }),
                         list->kids.end());
        if (list->kids.size() != before)
            editor.project.dirty = true;
    }
    logln(editor.log, merge_collision(editor, renderer, fs::u8path(file), prefix, cell, ok));
}

// mergeplacedcollision prefix [cell]: merges the placed models' collision into cells.
static void do_merge_placed_collision(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string prefix;
    float cell = 64;
    line.in >> prefix >> cell;
    bool ok = false;
    begin_command(editor.project, "Merge placed collision");
    logln(editor.log, merge_placed_collision(editor, renderer, prefix, cell, ok));
}

// deletebox x0 z0 x1 z1 [keep]: deletes placed models centred in the box, except names containing keep.
static void do_delete_box(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    float box[4] = {0, 0, 0, 0};
    std::string keep;
    line.in >> box[0] >> box[1] >> box[2] >> box[3] >> keep;
    std::vector<Sel> found;
    for (auto& instance : editor.project.inst)
        if (instance.list == L_VISUAL && instance.model) {
            float centerX = (instance.wmin.x + instance.wmax.x) / 2, centerZ = (instance.wmin.z + instance.wmax.z) / 2;
            if (centerX < box[0] || centerX > box[2] || centerZ < box[1] || centerZ > box[3])
                continue;
            if (!keep.empty() &&
                gets(obj(editor.project, L_VISUAL, instance.index), "model_name").find(keep) != std::string::npos)
                continue;
            found.push_back({L_VISUAL, instance.index});
        }
    if (!found.empty()) {
        begin_command(editor.project, "Delete in box");
        delete_objects(editor, renderer, found);
        rebuild(editor, renderer);
    }
    logln(editor.log, line.text + ": " + std::to_string(found.size()) + " deleted");
}

// deletemodels part: deletes every placed model whose name contains part.
static void do_delete_models(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string part;
    line.in >> part;
    std::vector<Sel> found;
    if (bc::Node* visuals = list_node(editor.project, L_VISUAL))
        for (int visualIndex = 0; visualIndex < (int)visuals->kids.size(); visualIndex++)
            if (!part.empty() && gets(&visuals->kids[visualIndex], "model_name").find(part) != std::string::npos)
                found.push_back({L_VISUAL, visualIndex});
    if (!found.empty()) {
        begin_command(editor.project, "Delete models");
        delete_objects(editor, renderer, found);
        rebuild(editor, renderer);
    }
    logln(editor.log, line.text + ": " + std::to_string(found.size()) + " deleted");
}

// newproject base variant [keep] [plate]: makes a new map from a base map and opens it.
static void do_new_project(Editor& editor, Renderer& renderer, UiState& ui, const DoLine& line) {
    std::string base, variant;
    int keep = 2;
    float plate = 400;
    line.in >> base >> variant >> keep >> plate;
    bool ok = false;
    logln(editor.log, new_project(editor, renderer, base, variant, keep, plate, ok));
    if (ok)
        new_open(editor, renderer, ui, base.substr(0, base.find('/')) + "/" + variant);
    logln(editor.log, editor.log.status);
}

// importsky / importclouds file name [layout] [strength]: imports a sky or cloud picture and applies it.
static void do_import_sky(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, name, layout = "panorama";
    float strength = 1;
    line.in >> file >> name >> layout >> strength;
    bool ok = false, clouds = line.op == "importclouds";
    logln(editor.log, sky_import(editor.settings, editor.vfs, renderer, file, name, clouds, layout != "dome",
                                 layout != "plain", ok));
    if (ok)
        sky_apply(editor.project, editor.log, name, clouds, strength, 0, true, true);
    logln(editor.log, editor.log.status);
}

// importsound file name: imports a sound and places an emitter for it.
static void do_import_sound(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, name;
    line.in >> file >> name;
    bool ok = false;
    logln(editor.log, sound_import(editor.settings, editor.vfs, editor.sounds, file, name, 1, ok));
    if (ok) {
        sound_place(editor, renderer, name, false);
        logln(editor.log, editor.log.status);
    }
}

// spawnsat x y z: every spawn at one spot (tests).
static void do_spawns_at(Editor& editor, Renderer&, UiState&, const DoLine& line) {
    float at[3] = {0, 0, 0};
    line.in >> at[0] >> at[1] >> at[2];
    int moved = 0;
    begin_command(editor.project, "Move spawns");
    if (bc::Node* spawns = list_node(editor.project, L_RESPAWN))
        for (auto& spawn : spawns->kids) {
            setv(&spawn, "position", at);
            moved++;
        }
    editor.project.dirty = true;
    logln(editor.log, line.text + ": " + std::to_string(moved) + " spawns moved");
}

static double luminance_of(const float* rgb) {
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
}

struct ProbeCheckTotals {
    int compared = 0;
    double ratio = 0, agree = 0, mappingScore[48] = {};
};

// Scores every permutation and sign of the cube axes by its band 1's cosine with the stored band 1.
static void score_axis_mappings(const std::vector<float>& cube, const float stored[9][3], double mappingScore[48]) {
    // Radiance-weighted direction sum in the cube's own axes; only its direction is used (cosines below), so it needs
    // no division by the total weight.
    double raw[3] = {0, 0, 0};
    for (int face = 0; face < 6; face++)
        for (int row = 0; row < 64; row++)
            for (int column = 0; column < 64; column++) {
                float faceU = 2 * (column + 0.5f) / 64 - 1, faceV = 2 * (row + 0.5f) / 64 - 1;
                const float directions[6][3] = {{1, -faceV, -faceU}, {-1, -faceV, faceU}, {faceU, 1, faceV},
                                                {faceU, -1, -faceV}, {faceU, -faceV, 1},  {-faceU, -faceV, -1}};
                float len =
                    sqrtf(directions[face][0] * directions[face][0] + directions[face][1] * directions[face][1] +
                          directions[face][2] * directions[face][2]);
                const float* texel = &cube[((size_t)face * 64 * 64 + (size_t)row * 64 + column) * 3];
                double luminance = 0.2126 * texel[0] + 0.7152 * texel[1] + 0.0722 * texel[2];
                double texelWeight = 1 / pow(1 + faceU * faceU + faceV * faceV, 1.5);
                for (int axis = 0; axis < 3; axis++)
                    raw[axis] += luminance * texelWeight * directions[face][axis] / len;
            }
    double target[3] = {luminance_of(stored[3]), luminance_of(stored[1]),
                        luminance_of(stored[2])};  // sh3 x, sh1 y, sh2 z
    double targetLength = sqrt(target[0] * target[0] + target[1] * target[1] + target[2] * target[2]);
    const int perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (int perm = 0; perm < 6; perm++)
        for (int signs = 0; signs < 8; signs++) {
            double mapped[3];
            for (int axis = 0; axis < 3; axis++)
                mapped[axis] = raw[perms[perm][axis]] * ((signs >> axis) & 1 ? -1 : 1);
            double mappedLength = sqrt(mapped[0] * mapped[0] + mapped[1] * mapped[1] + mapped[2] * mapped[2]);
            if (mappedLength > 0 && targetLength > 0)
                mappingScore[perm * 8 + signs] +=
                    (mapped[0] * target[0] + mapped[1] * target[1] + mapped[2] * target[2]) /
                    (mappedLength * targetLength);
        }
}

static bool check_probe(Editor& editor, Renderer& renderer, UiState& ui, const bc::Node& object, int disk,
                        ProbeCheckTotals& totals) {
    float at[3], stored[9][3] = {};
    getv(&object, "position", at);
    float ev = getf(&object, "capture_exposure_value", 12);
    for (int coefficient = 0; coefficient < 9; coefficient++)
        getv(&object, ("sh_coefficient_" + std::to_string(coefficient)).c_str(), stored[coefficient]);
    std::vector<float> cube;
    float mine[9][3];
    renderer.skyDiskScale = 0.001f;
    bool done = bake_capture(editor, renderer, ui, {at[0], at[1], at[2]}, 64, ev, cube);
    renderer.skyDiskScale = 1;
    if (!done) {
        logln(editor.log, "capture failed");
        return false;
    }
    if (disk)
        bake_add_sun(editor, renderer, cube, 64, ev, {at[0], at[1], at[2]});
    bake_sh(cube, 64, mine);
    score_axis_mappings(cube, stored, totals.mappingScore);
    double dcMine = luminance_of(mine[0]), dcStored = luminance_of(stored[0]);
    int sameSign = 0;
    for (int band = 1; band < 4; band++)
        if ((luminance_of(mine[band]) >= 0) == (luminance_of(stored[band]) >= 0))
            sameSign++;
    char text[300];
    snprintf(text, sizeof text,
             "probe %s: DC mine %.3f stored %.3f ratio %.2f | band 1 mine %.3f %.3f %.3f stored %.3f %.3f %.3f",
             gets(&object, "name").c_str(), dcMine, dcStored, dcStored > 0 ? dcMine / dcStored : 0,
             luminance_of(mine[1]), luminance_of(mine[2]), luminance_of(mine[3]), luminance_of(stored[1]),
             luminance_of(stored[2]), luminance_of(stored[3]));
    logln(editor.log, text);
    if (dcStored > 0) {
        totals.ratio += log(std::max(dcMine, 1e-6) / dcStored);
        totals.compared++;
    }
    totals.agree += sameSign;
    return true;
}

static void log_best_mappings(Log& log, const ProbeCheckTotals& totals) {
    const char* permName[6] = {"x y z", "x z y", "y x z", "y z x", "z x y", "z y x"};
    std::vector<std::pair<double, int>> ranked;
    for (int mapping = 0; mapping < 48; mapping++)
        ranked.push_back({totals.mappingScore[mapping] / totals.compared, mapping});
    std::sort(ranked.rbegin(), ranked.rend());
    for (int rank = 0; rank < 4; rank++) {
        int mapping = ranked[rank].second;
        char text[160];
        snprintf(text, sizeof text, "mapping %s signs %c%c%c: mean cosine %.3f", permName[mapping / 8],
                 (mapping & 1) ? '-' : '+', (mapping & 2) ? '-' : '+', (mapping & 4) ? '-' : '+', ranked[rank].first);
        logln(log, text);
    }
}

// probecheck [every] [disk]: compares captures at the shipped probes with their stored SH9.
static void do_probe_check(Editor& editor, Renderer& renderer, UiState& ui, const DoLine& line) {
    int every = 1, disk = 0;
    line.in >> every >> disk;
    int seen = 0;
    ProbeCheckTotals totals;
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (clients)
        for (auto& object : clients->kids)
            if (gets(&object, "game_object_type") == "environment_probe" && seen++ % std::max(every, 1) == 0)
                if (!check_probe(editor, renderer, ui, object, disk, totals))
                    break;
    if (totals.compared)
        log_best_mappings(editor.log, totals);
    if (totals.compared)
        logln(editor.log, "probecheck: " + std::to_string(totals.compared) + " probes, geometric mean DC ratio " +
                              std::to_string(exp(totals.ratio / totals.compared)) + ", band 1 signs agree " +
                              std::to_string(totals.agree / (3.0 * totals.compared) * 100) + " %");
}

// bakelight [cell] [size] [ev] [keep]: the probe baker.
static void do_bake_light(Editor& editor, Renderer& renderer, UiState& ui, const DoLine& line) {
    float cell = 16, ev = 12;
    int size = 128, keep = 0;
    line.in >> cell >> size >> ev >> keep;
    renderer.probeBake.keepLevelProbes = keep != 0;
    bool ok = false;
    logln(editor.log, probe_bake(editor, renderer, ui, cell, size, ev, nullptr, nullptr, ok));
}

// Optional x y z; the view's ground point otherwise.
static void read_import_origin(Editor& editor, Renderer& renderer, std::istringstream& in, SceneOptions& options) {
    if (!(in >> options.offset[0] >> options.offset[1] >> options.offset[2]))
        scene_default_origin(editor, renderer, options.offset);
}

// importvegetation file name [x y z]: imports a vegetation scene.
static void do_import_vegetation(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, name;
    SceneOptions so;
    line.in >> file >> name;
    read_import_origin(editor, renderer, line.in, so);
    bool ok = false;
    logln(editor.log, vegetation_import(editor, renderer, fs::u8path(file), name, so, ok));
}

// importterrain file name [x y z]: imports a terrain.
static void do_import_terrain(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, name;
    SceneOptions so;
    line.in >> file >> name;
    read_import_origin(editor, renderer, line.in, so);
    bool ok = false;
    logln(editor.log, terrain_import(editor, renderer, fs::u8path(file), name, so, ok));
}

// importscene file name scale zup [x y z]: imports a whole scene.
static void do_import_scene(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, name;
    SceneOptions so;
    int zup = 0;
    line.in >> file >> name >> so.imp.scale >> zup;
    read_import_origin(editor, renderer, line.in, so);
    so.imp.zUp = zup != 0;
    bool ok = false;
    logln(editor.log, scene_import(editor, renderer, fs::u8path(file), name, so, true, ok));
}

// assetwindow tab: opens the Import asset window on a tab (pictures of it).
static void do_asset_window(Editor&, Renderer&, UiState& ui, const DoLine& line) {
    int tab = 0;
    line.in >> tab;
    ui.showImport2 = true;
    ui.assetTab = tab + 10;
}

// importtexture file target [replace] [kind: 0 colour, 1 normal (DXT5nm), 2 grey] [largest side].
static void do_import_texture(Editor& editor, Renderer& renderer, UiState&, const DoLine& line) {
    std::string file, target;
    int replace = 0, kind = 0, largest = 2048;
    line.in >> file >> target >> replace >> kind >> largest;
    bool ok = false;
    logln(editor.log,
          texture_import(editor.settings, editor.vfs, renderer, file, target, replace != 0, kind, largest, false, ok));
}

struct DoCommand {
    const char* name;
    void (*run)(Editor& editor, Renderer& renderer, UiState& ui, const DoLine& line);
};

// Edits are one undo command each, as in the UI. bakeask, playask and progress are read by shot_view_setup.
static const DoCommand kDoCommands[] = {
    {"raise", do_ground_stroke},
    {"lower", do_ground_stroke},
    {"place", do_place},
    {"decal", do_decal},
    {"set", do_set_property},
    {"env", do_set_property},
    {"undo", do_undo_redo},
    {"redo", do_undo_redo},
    {"save", do_save},
    {"erodemap", do_erodemap},
    {"grasslayers", do_grass_layers},
    {"placegroup", do_groups},
    {"deletegroups", do_groups},
    {"modelfilter", do_model_filter},
    {"mergecollision", do_merge_collision},
    {"mergeplacedcollision", do_merge_placed_collision},
    {"deletebox", do_delete_box},
    {"deletemodels", do_delete_models},
    {"newproject", do_new_project},
    {"importsky", do_import_sky},
    {"importclouds", do_import_sky},
    {"importsound", do_import_sound},
    {"spawnsat", do_spawns_at},
    {"probecheck", do_probe_check},
    {"bakelight", do_bake_light},
    {"importvegetation", do_import_vegetation},
    {"importterrain", do_import_terrain},
    {"importscene", do_import_scene},
    {"assetwindow", do_asset_window},
    {"importtexture", do_import_texture},
};

static void run_do_commands(Editor& editor, Renderer& renderer, UiState& ui, const std::vector<std::string>& commands) {
    for (auto& text : commands) {
        std::istringstream in(text);
        std::string op;
        in >> op;
        for (auto& command : kDoCommands)
            if (op == command.name) {
                command.run(editor, renderer, ui, DoLine{text, op, in});
                break;
            }
    }
}

static void write_do_log(Log& log, const fs::path& out) {
    if (FILE* file = _wfopen((out.wstring() + L".log").c_str(), L"wb")) {
        std::lock_guard<std::mutex> lock(log.mutex);
        fwrite(log.text.data(), 1, log.text.size(), file);
        fclose(file);
    }
}

// --preview: one model's preview picture, 256 px, turned by the time in seconds, with the --preview-show overlays.
static int shot_preview(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    const int size = 256;
    ModelPreview& preview = renderer.preview;
    ModelPane& pane = ui.browser.models;
    model_info_start(pane.info, editor.vfs, args.shotPreview);
    model_info_step(pane.info, editor.vfs, deadline_in(60000));
    preview_show(renderer, preview, args.shotPreview, pane.options.lod == 0 ? -1 : pane.options.lod);
    if (!preview_load(editor.vfs, renderer, preview, deadline_in(60000)) || preview.model.surfaces.empty())
        return 3;
    std::vector<uint32_t> colours;
    for (const std::string& type : pane.info.faceTypes)
        colours.push_back(surface_colour(type));
    preview_set_collision(renderer, preview, pane.info.collision, colours);
    XMFLOAT3 low = preview.model.bmin, high = preview.model.bmax;
    if (pane.options.human)
        human_bounds(preview.model, low, high);
    orbit_frame(pane.orbit, low, high);
    pane.orbit.yaw += args.shotTime * 0.6f;
    preview_draw(renderer, preview, pane.orbit, pane.options, studio_light(pane.options.background), size);
    write_bmp(renderer, args.out, preview.target.texture, size, size);
    return 0;
}

static void shot_view_setup(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    const std::vector<float>& camArgs = args.camArgs;
    const std::vector<std::string>& shotDo = args.shotDo;
    if (camArgs.size() == 5) {
        renderer.cam.pos = {camArgs[0], camArgs[1], camArgs[2]};
        renderer.cam.yaw = camArgs[3];
        renderer.cam.pitch = camArgs[4];
    }
    editor.sel = args.shotSel;
    if (args.shotFrame)
        frame_selection(editor, renderer);
    editor.settings.workspaces = {
        Workspace{"offscreen check", editor.settings.game069.u8string(), editor.settings.game047.u8string()}};
    editor.settings.wsOpen = 0;  // panels need an open game folder
    if (std::find(shotDo.begin(), shotDo.end(), "bakeask") != shotDo.end())
        request_bake(editor, ui);
    if (std::find(shotDo.begin(), shotDo.end(), "playask") != shotDo.end())
        ui.showPlayIntro = true;
    if (std::find(shotDo.begin(), shotDo.end(), "progress") != shotDo.end()) {
        int task = task_begin(editor.tasks, "bake", "Bake " + editor.project.name, "starting Python", true);
        apply_progress_line(editor.tasks, task, parse_progress_line("[stage 3/9] collect"));
        apply_progress_line(editor.tasks, task, parse_progress_line("[187/320] packing textures/level_01/swamp.dds"));
    }
}

static int shot_game_view(Editor& editor, Renderer& renderer, UiState& ui, const fs::path& out) {
    renderer.gameView.follow = true;
    renderer.gameView.width = (int)kShotWidth;
    renderer.gameView.height = (int)kShotHeight;
    for (int frame = 0; frame < 60 && renderer.gameView.error.empty(); frame++)
        gv_render(editor, renderer, ui, 0.1f, true);  // auto exposure settles
    if (!renderer.gameView.ok) {
        FILE* errorFile = _wfopen((out.wstring() + L".txt").c_str(), L"wb");
        if (errorFile) {
            fputs(renderer.gameView.error.c_str(), errorFile);
            fclose(errorFile);
        }
        return 3;
    }
    write_bmp(renderer, out, renderer.gameView.out, kShotWidth, kShotHeight);
    float transmittance[3] = {-1, -1, -1};
    atm_sun_transmittance(editor.project, renderer, renderer.cam.pos.y, transmittance);
    std::string info = "ev " + std::to_string(renderer.gameView.image.ev) + " source " + renderer.gameView.source +
                       " sunT " + std::to_string(transmittance[0]) + " " + std::to_string(transmittance[1]) + " " +
                       std::to_string(transmittance[2]) + atm_debug(editor.project, renderer) + "\n";
    write_text(out.wstring() + L".txt", info);
    return 0;
}

static void shot_scene(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    UINT width = args.shotWidth, height = args.shotHeight;
    if (args.shotGizmo >= 0)
        editor.tools.gizmo = args.shotGizmo;
    // Screen positions (gizmo, picking) use the renderer's size: this picture's with --gizmo or the mouse options;
    // other shots keep the window's, so their check pictures stay the same.
    UINT windowWidth = renderer.width, windowHeight = renderer.height;
    if (args.shotGizmo >= 0 || !args.shotMouse.empty()) {
        renderer.width = width;
        renderer.height = height;
    }
    D3D11_TEXTURE2D_DESC textureDesc{
        width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET,
        0,     0};
    ID3D11Texture2D* renderTarget = nullptr;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &renderTarget);
    D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ID3D11RenderTargetView* rtv = nullptr;
    renderer.dev->CreateRenderTargetView(renderTarget, &viewDesc, &rtv);
    SceneDepth depth = create_scene_depth(renderer, width, height);
    if (args.shotUi) {
        start_offscreen_ui(editor, renderer, ui, theme::ui_scale(args.uiScale, 1, (int)height));
        scan_lists(editor);
        if (ui.browser.shown)
            settle_browser(editor, renderer, ui, width, height);
        // --gizmo: one scene pass first, so the gizmo has this picture's camera matrices to draw with
        bool viewport = args.shotGizmo >= 0;
        if (viewport)
            render_scene(editor, renderer, ui, width, height, rtv, depth);
        draw_ui_frames(editor, renderer, ui, width, height, 3, viewport);
        play_mouse(editor, renderer, ui, width, height, args.shotMouse, viewport);
    }
    render_scene(editor, renderer, ui, width, height, rtv, depth);
    if (args.shotUi) {
        D3D11_RENDER_TARGET_VIEW_DESC uiViewDesc{};
        uiViewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        uiViewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ID3D11RenderTargetView* urtv = nullptr;
        renderer.dev->CreateRenderTargetView(renderTarget, &uiViewDesc, &urtv);
        renderer.ctx->OMSetRenderTargets(1, &urtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        release(urtv);
    }
    write_bmp(renderer, args.out, renderTarget, width, height);
    renderer.width = windowWidth;
    renderer.height = windowHeight;
    std::string info = "instances " + std::to_string(editor.project.inst.size()) + " models " +
                       std::to_string(renderer.models.size()) + " textures " +
                       std::to_string(renderer.textures.size()) + " probes " +
                       std::to_string(editor.project.probes.size()) + " grass " +
                       std::to_string(editor.project.grass.size()) + " ev " + std::to_string(renderer.view.ev) + "\n";
    write_text(args.out.wstring() + L".txt", info);
}

// Debug (VOSTOK_DUMP_SHADOW): the near shadow map as raw floats and as an 8-bit PGM (contrast around its mean depth).
static void dump_shadow_map(const Renderer& renderer, const fs::path& out) {
    D3D11_TEXTURE2D_DESC textureDesc;
    renderer.shadowTex->GetDesc(&textureDesc);
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.BindFlags = 0;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &staging);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (staging) {
        renderer.ctx->CopyResource(staging, renderer.shadowTex);
    }
    if (staging && SUCCEEDED(renderer.ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        auto at = [&](UINT column, UINT row) {
            return ((float*)((uint8_t*)mapped.pData + row * mapped.RowPitch))[column];
        };
        double mean = 0;
        int count = 0;
        for (UINT row = 0; row < SHADOW; row++)
            for (UINT column = 0; column < SHADOW; column++)
                if (at(column, row) < 1) {
                    mean += at(column, row);
                    count++;
                }
        mean /= std::max(count, 1);
        std::vector<uint8_t> pixels(SHADOW * SHADOW);
        for (UINT row = 0; row < SHADOW; row++)
            for (UINT column = 0; column < SHADOW; column++)
                pixels[row * SHADOW + column] = (uint8_t)std::clamp(128 + (at(column, row) - mean) * 6000, 0.0, 255.0);
        if (FILE* rawFile = _wfopen((out.wstring() + L".shadow.f32").c_str(), L"wb")) {
            for (UINT row = 0; row < SHADOW; row++)
                fwrite((uint8_t*)mapped.pData + row * mapped.RowPitch, 4, SHADOW, rawFile);
            fclose(rawFile);
        }
        renderer.ctx->Unmap(staging, 0);
        if (FILE* pgmFile = _wfopen((out.wstring() + L".shadow.pgm").c_str(), L"wb")) {
            fprintf(pgmFile, "P5\n%u %u\n255\n", SHADOW, SHADOW);
            fwrite(pixels.data(), 1, pixels.size(), pgmFile);
            fclose(pgmFile);
        }
    }
    if (staging)
        staging->Release();
}

// --shot <map> <out.bmp> [--cam x y z yaw pitch] [--ui] [--gameview] [--do "command"] ...
int cli_shot(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    const fs::path& out = args.out;
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    run_do_commands(editor, renderer, ui, args.shotDo);
    if (!args.shotDo.empty())
        write_do_log(editor.log, out);
    if (args.heightCell > 0)  // --shot project out.raw --heightmap cell: ground + out.raw.water
        return write_heightmap(editor, renderer, out, args.heightCell) &&
                       write_heightmap(editor, renderer, out.wstring() + L".water", args.heightCell, true)
                   ? 0
                   : 3;
    if (!args.shotPreview.empty())
        return shot_preview(editor, renderer, ui, args);
    shot_view_setup(editor, renderer, ui, args);
    if (args.shotGame)
        return shot_game_view(editor, renderer, ui, out);
    shot_scene(editor, renderer, ui, args);
    if (_wgetenv(L"VOSTOK_DUMP_SHADOW"))
        dump_shadow_map(renderer, out);
    return 0;
}
