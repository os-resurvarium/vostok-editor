#include "project/decals.h"
#include "app/commands.h"
#include "app/editor.h"
#include "core/nodes.h"
#include "project/edits.h"
#include "project/editor_data.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"

// Field order as the shipped maps have it; the game stores clip and alpha angle as negative ints.
static bc::Node new_decal_object() {
    bc::Node clipAngle = new_int_field("clip_angle", 0);
    clipAngle.set_int(-90);
    bc::Node alphaAngle = new_int_field("alpha_angle", 0);
    alphaAngle.set_int(-90);
    bc::Node object;
    object.type = bc::TABLE;
    object.kids = {new_bool_field("projection_on_terrain_geometry", true),
                   new_text_field("decal_material", ""),
                   new_bool_field("projection_on_static_geometry", true),
                   new_text_field("game_object_type", "decal"),
                   clipAngle,
                   new_text_field("full_name", ""),
                   new_vector_field("pivot", 0, 0, 0),
                   new_vector_field("rotation", 0, 0, 0),
                   new_vector_field("scale", 1, 1, 1),
                   new_text_field("tool_name", "misc"),
                   new_bool_field("is_enabled", true),
                   new_int_field("decal_width", 1),
                   new_text_field("name", ""),
                   alphaAngle,
                   new_int_field("decal_height", 1),
                   new_bool_field("projection_on_foliage_geometry", false),
                   new_text_field("lib_name", "base:decal"),
                   new_bool_field("projection_on_particle_geometry", true),
                   new_bool_field("is_scripted", false),
                   new_vector_field("position", 0, 0, 0),
                   new_bool_field("projection_on_skeleton_geometry", true),
                   new_int_field("decal_far_distance", 1),
                   new_text_field("guid_path", kNewGuidPath),
                   new_int_field("draw_priority", 0)};
    return object;
}
// A new decal copies the map's first one, so it keeps the map's field set and types.
static const bc::Node* decal_template(Project& project) {
    if (const bc::Node* clients = list_node(project, L_CLIENT))
        for (const bc::Node& object : clients->kids)
            if (gets(&object, "game_object_type") == "decal")
                return &object;
    return nullptr;
}
// Through text, so a whole number stays an int when the field is one (the game stores both kinds).
static void set_number(bc::Node& object, const char* field, float value) {
    char text[32];
    snprintf(text, sizeof text, "%.9g", value);
    set_field(object, field, text);
}

// The game projects along local +z onto surfaces facing back along it, so local z must point into the surface.
static void decal_rotation(XMFLOAT3 normal, float yaw, float rotation[3]) {
    XMVECTOR into = -XMVector3Normalize(XMLoadFloat3(&normal));
    XMVECTOR helper = fabsf(XMVectorGetY(into)) > 0.99f ? XMVectorSet(0, 0, 1, 0) : XMVectorSet(0, 1, 0, 0);
    XMVECTOR side = XMVector3Normalize(XMVector3Cross(helper, into));
    XMVECTOR up = XMVector3Cross(into, side);
    XMMATRIX frame(side, up, into, XMVectorSet(0, 0, 0, 1));
    euler_of(XMMatrixRotationZ(-yaw) * frame, rotation);
}

// normal: the surface's, toward the camera. Returns the index in the client objects, -1 when the map has none.
int place_decal(Editor& editor, Renderer& renderer, const std::string& material, XMFLOAT3 point, XMFLOAT3 normal,
                float yaw, const std::string& commandName) {
    bc::Node* clients = list_node(editor.project, L_CLIENT);
    if (!clients)
        return -1;
    const bc::Node* found = decal_template(editor.project);
    bc::Node object = found ? *found : new_decal_object();
    begin_command(editor.project, commandName);
    fresh_guid(object);
    strip_editor_fields(object);
    std::string shortName = material.substr(material.rfind('/') + 1);
    XMVECTOR facing = XMVector3Normalize(XMLoadFloat3(&normal));
    XMFLOAT3 start;
    XMStoreFloat3(&start, XMLoadFloat3(&point) + facing * (kNewDecalDepth * 0.5f));
    float position[3] = {start.x, start.y, start.z}, rotation[3];
    const float one[3] = {1, 1, 1};
    decal_rotation(normal, yaw, rotation);
    set_field(object, "decal_material", material);
    set_field(object, "name", shortName);
    set_field(object, "full_name", "decals/" + shortName);
    set_number(object, "decal_width", kNewDecalSize);
    set_number(object, "decal_height", kNewDecalSize);
    set_number(object, "decal_far_distance", kNewDecalDepth);
    set_number(object, "draw_priority", 0);
    setv(&object, "position", position);
    setv(&object, "rotation", rotation);
    setv(&object, "scale", one);
    clients->kids.push_back(std::move(object));
    int index = (int)clients->kids.size() - 1;
    rebuild(editor, renderer);
    select_only(editor, {L_CLIENT, index});
    editor.project.dirty = true;
    editor.log.status = "placed decal " + material;
    return index;
}

int drop_decal(Editor& editor, Renderer& renderer, const std::string& material, FXMVECTOR rayOrigin, FXMVECTOR rayDir) {
    Hit hit = pick(editor, rayOrigin, rayDir, -1, -1, true);
    if (hit.inst < 0) {
        editor.log.status = "no surface there";
        return -1;
    }
    return place_decal(editor, renderer, material, hit.point, hit.normal, editor.tools.placeYaw, "Drag in " + material);
}

int place_decal_at_view_centre(Editor& editor, Renderer& renderer, const std::string& material) {
    XMVECTOR cameraPos = XMLoadFloat3(&renderer.cam.pos);
    XMVECTOR forward = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                                   cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
    Hit hit = pick(editor, cameraPos, forward, -1, -1, true);
    if (hit.inst < 0) {
        editor.log.status = "the view's middle meets no surface";
        return -1;
    }
    return place_decal(editor, renderer, material, hit.point, hit.normal, 0, "Place decal " + material);
}

int set_decal_material(Editor& editor, Renderer& renderer, const std::vector<Sel>& decals,
                       const std::string& material) {
    begin_command(editor.project, "Set decal material " + material);
    int changed = 0;
    for (const Sel& decal : decals) {
        bc::Node* object = obj(editor.project, decal.list, decal.index);
        if (!object || gets(object, "game_object_type") != "decal")
            continue;
        set_field(*object, "decal_material", material);
        refresh(editor.project, editor.vfs, renderer, decal.list, decal.index);
        changed++;
    }
    editor.project.dirty = changed > 0;
    editor.log.status = "decal material set on " + std::to_string(changed) + ": " + material;
    return changed;
}

// Metres. The caller begins the command (a handle drag is one command).
void set_decal_size(Project& project, bc::Node& decal, const char* field, float size) {
    set_number(decal, field, std::max(roundf(size * 1000) / 1000, 0.01f));
    project.dirty = true;
}

std::vector<Sel> selected_decals(Editor& editor) {
    std::vector<Sel> decals;
    for (const Sel& selected : sel_list(editor))
        if (gets(obj(editor.project, selected.list, selected.index), "game_object_type") == "decal")
            decals.push_back(selected);
    return decals;
}

// The primary selected decal's material, else the one the map's decals use most.
std::string last_decal_material(Editor& editor) {
    std::vector<Sel> decals = selected_decals(editor);
    if (!decals.empty())
        return gets(obj(editor.project, decals[0].list, decals[0].index), "decal_material");
    std::map<std::string, int> counts;
    if (const bc::Node* clients = list_node(editor.project, L_CLIENT))
        for (const bc::Node& object : clients->kids)
            if (gets(&object, "game_object_type") == "decal")
                counts[gets(&object, "decal_material")]++;
    std::string best;
    int bestCount = 0;
    for (const auto& [name, count] : counts)
        if (count > bestCount) {
            best = name;
            bestCount = count;
        }
    return best;
}
