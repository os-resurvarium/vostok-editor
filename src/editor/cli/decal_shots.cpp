// Headless --decal-shots: decal-heavy spots of the shipped maps drawn by the game view, to compare with the game.
#include "cli/cli.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "game/decals.h"
#include "project/project.h"
#include "render/capture.h"
#include "render/gameview.h"
#include "render/renderer.h"
#include "tools/picking.h"
#include "tools/viewport.h"

static constexpr UINT kShotWidth = 1280;
static constexpr UINT kShotHeight = 720;

// x, z: the middle of the decal cluster; the decal nearest it is framed.
struct DecalSpot {
    const char* map;
    float x, z;
    const char* why;
};
static const DecalSpot kSpots[] = {
    {"level_01/day_tdm_v1", -46.9f, 20.2f, "4 materials, priorities 0 and 2, on a hillside village"},
    {"arena_01/default", -73.9f, 36.8f, "18 materials, priorities 0-2"},
    {"level_03/day_tdm", -45.5f, -71.2f, "18 materials, priorities 0-1 (a factory hall)"},
    {"level_10/day_slr_props_1", -2.1f, 52.2f, "15 materials, priorities 0-3"},
    {"sad_abandoned_base/default", -25.3f, -16.1f, "67 decals within 12 m, the densest spot"},
    {"level_08/day_tdm_v1", -52.4f, 42.8f, "13 materials, 24 decals on a slope"},
    {"level_09/day_tdm_v2", -8.2f, 4.2f, "11 materials, priorities 0, 1 and 3"},
    {"level_11/day_tdm", -1.5f, 2.1f, "167 decals within 12 m; the map with the most decals (422)"},
    {"level_02/day_sad", 46.7f, 105.5f, "8 materials, 55 decals on the map"},
    {"pve_01/v2_maze2", 389.1f, 234.3f, "7 materials in the PvE maze"},
};

static int nearest_decal(Project& project, float x, float z) {
    int best = -1;
    float bestDistance = 1e30f;
    const bc::Node* clients = list_node(project, L_CLIENT);
    for (int index = 0; clients && index < (int)clients->kids.size(); index++) {
        const bc::Node& object = clients->kids[index];
        if (gets(&object, "game_object_type") != "decal")
            continue;
        float position[3] = {0, 0, 0};
        getv(&object, "position", position);
        float distance = (position[0] - x) * (position[0] - x) + (position[2] - z) * (position[2] - z);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = index;
        }
    }
    return best;
}
static int decal_count(Project& project) {
    int count = 0;
    if (const bc::Node* clients = list_node(project, L_CLIENT))
        for (const bc::Node& object : clients->kids)
            count += gets(&object, "game_object_type") == "decal";
    return count;
}
// Looks along the projection axis (a floor decal's view tilted), from as far back as nothing blocks.
static void face_decal(Editor& editor, Camera& camera, const Decal& decal) {
    XMMATRIX turn = rotation_of(&decal.rotation.x);
    XMVECTOR axis = turn.r[2];
    XMVECTOR surface = XMLoadFloat3(&decal.position) + axis * (decal.depth * 0.5f);
    XMVECTOR look = XMVectorGetY(axis) < -0.8f ? XMVector3Normalize(axis + XMVectorSet(0.5f, 0, 0.8f, 0)) : axis;
    float distance = 2;
    for (float tried : {7.f, 5.f, 3.5f}) {
        Hit blocked = pick(editor, surface - look * 0.05f, -look, -1, -1, true);
        if (blocked.inst < 0 || blocked.distance > tried) {
            distance = tried;
            break;
        }
    }
    XMStoreFloat3(&camera.pos, surface - look * distance);
    camera.yaw = atan2f(XMVectorGetX(look), XMVectorGetZ(look));
    camera.pitch = asinf(std::clamp(XMVectorGetY(look), -1.f, 1.f));
}

static std::string shoot(Editor& editor, Renderer& renderer, UiState& ui, int number, const DecalSpot& spot,
                         const fs::path& folder) {
    char text[600];
    if (!open_project(editor, renderer, spot.map)) {
        snprintf(text, sizeof text, "%02d %s: cannot open\n", number, spot.map);
        return text;
    }
    int framed = nearest_decal(editor.project, spot.x, spot.z);
    face_decal(editor, renderer.cam, read_decal(*obj(editor.project, L_CLIENT, framed)));
    renderer.gameView.follow = true;
    renderer.gameView.width = (int)kShotWidth;
    renderer.gameView.height = (int)kShotHeight;
    for (int frame = 0; frame < 40; frame++)
        gv_render(editor, renderer, ui, 0.1f, true);  // the auto exposure settles
    std::string file = spot.map;
    std::replace(file.begin(), file.end(), '/', '_');
    char prefix[8];
    snprintf(prefix, sizeof prefix, "%02d_", number);
    write_bmp(renderer, folder / (prefix + file + ".bmp"), renderer.gameView.out, kShotWidth, kShotHeight);
    const Camera& camera = renderer.cam;
    snprintf(text, sizeof text,
             "%02d %s: camera %.2f %.2f %.2f yaw %.3f pitch %.3f (decal %d framed); %d decals on the map, %d in view, "
             "%d drawn (%s)\n",
             number, spot.map, camera.pos.x, camera.pos.y, camera.pos.z, camera.yaw, camera.pitch, framed,
             decal_count(editor.project), renderer.decals.visible, renderer.decals.drawn, spot.why);
    return text;
}

int cli_decal_shots(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    if (!args.vfsOk)
        return 2;
    std::error_code error;
    fs::create_directories(args.out, error);
    std::string report;
    int number = 1;
    for (const DecalSpot& spot : kSpots)
        report += shoot(editor, renderer, ui, number++, spot, args.out);
    if (FILE* file = _wfopen((args.out / "decal_shots.txt").c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return report.find("cannot open") == std::string::npos ? 0 : 1;
}
