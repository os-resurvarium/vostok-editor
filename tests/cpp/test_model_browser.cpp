#include "browser/map_uses.h"
#include "browser/model_info.h"
#include "browser/orbit.h"
#include "core/common.h"
#include "game/collision_read.h"
#include "render/materials.h"
#include "test.h"
#include "test_nodes.h"

using test::array;
using test::int_field;
using test::table;
using test::text_field;

namespace {
// A collision file chunk: u32 type, u32 size, the data.
std::vector<uint8_t> chunk(uint32_t type, const void* data, size_t size) {
    std::vector<uint8_t> bytes(8 + size);
    uint32_t header[2] = {type, (uint32_t)size};
    memcpy(bytes.data(), header, 8);
    if (size)
        memcpy(bytes.data() + 8, data, size);
    return bytes;
}
// A collision's face file: the face names (chunk 27), then a face per triangle (chunk 28).
std::vector<uint8_t> face_file(const std::vector<std::string>& names, const std::vector<uint16_t>& faces) {
    std::vector<uint8_t> list = {(uint8_t)names.size(), 0};
    for (const std::string& name : names) {
        list.insert(list.end(), name.begin(), name.end());
        list.push_back(0);
    }
    std::vector<uint8_t> bytes = chunk(27, list.data(), list.size());
    std::vector<uint8_t> faceChunk = chunk(28, faces.data(), faces.size() * 2);
    bytes.insert(bytes.end(), faceChunk.begin(), faceChunk.end());
    return bytes;
}
void square_files(std::vector<uint8_t>& vertices, std::vector<uint8_t>& indices) {
    float points[12] = {0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1};
    uint32_t corners[6] = {0, 1, 2, 0, 2, 3};
    vertices = chunk(25, points, sizeof points);
    indices = chunk(26, corners, sizeof corners);
}
void write_bytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write((const char*)bytes.data(), (std::streamsize)bytes.size());
}
}  // namespace

TEST(material_textures_lists_texture_parameters_once) {
    bc::Node albedo = table("t_albedo", {text_field("value", "props/crate_d")});
    bc::Node normal = table("t_normal", {text_field("value", "props/crate_n")});
    bc::Node waves = table("normal_waves_texture", {text_field("value", "fx/waves")});
    bc::Node again = table("texture_diffuse", {text_field("value", "props/crate_d")});  // named twice: listed once
    bc::Node name = table("material_name", {text_field("value", "props/crate")});       // not a texture parameter
    bc::Node unset = table("t_emission", {text_field("value", "")});                    // empty: no texture
    bc::Node effect = table("effect", {albedo, normal, waves, again, name, unset});
    bc::Node root = table("", {table("material", {table("g_stage", {effect})})});
    std::vector<std::string> expected{"props/crate_d", "props/crate_n", "fx/waves"};
    CHECK(material_textures(root) == expected);
    CHECK(material_textures(table("", {})).empty());
}

TEST(material_albedo_of_terrain_is_its_first_layer) {
    // g_stage_terrain lists the mask and a normal map before the first layer's colour.
    bc::Node mask = table("texture_mask", {text_field("value", "terrain/level_02_mask")});
    bc::Node normal = table("texture_normal_0", {text_field("value", "terrain/grass_n")});
    bc::Node layer = table("texture_diffuse_0", {text_field("value", "terrain/grass_d")});
    bc::Node effect = table("effect", {mask, normal, layer});
    bc::Node root = table("", {table("material", {table("g_stage", {effect})})});
    CHECK(material_albedo(root) == "terrain/grass_d");
    CHECK(material_albedo(table("", {})).empty());
}

TEST(orbit_frames_turns_zooms_and_pans) {
    Orbit orbit;
    orbit_frame(orbit, {-1, 0, -2}, {1, 2, 2});
    CHECK_NEAR(orbit.target.x, 0, 1e-6);
    CHECK_NEAR(orbit.target.y, 1, 1e-6);
    float radius = sqrtf(4 + 4 + 16) / 2;
    CHECK_NEAR(orbit.fit, radius / sinf(kOrbitFov / 2) * 1.05f, 1e-4);
    CHECK_EQ(orbit.distance, orbit.fit);
    XMFLOAT3 eye = orbit_eye(orbit);
    float away = sqrtf((eye.x - orbit.target.x) * (eye.x - orbit.target.x) +
                       (eye.y - orbit.target.y) * (eye.y - orbit.target.y) +
                       (eye.z - orbit.target.z) * (eye.z - orbit.target.z));
    CHECK_NEAR(away, orbit.distance, 1e-4);
    CHECK(eye.y > orbit.target.y);  // pitched up: looking down at the model
    XMVECTOR clip = XMVector4Transform(XMVectorSet(0, 1, 0, 1), orbit_view_projection(orbit));
    CHECK_NEAR(XMVectorGetX(clip) / XMVectorGetW(clip), 0, 1e-4);
    CHECK_NEAR(XMVectorGetY(clip) / XMVectorGetW(clip), 0, 1e-4);
    float yaw = orbit.yaw;
    orbit_turn(orbit, 10, 1000);
    CHECK_NEAR(orbit.yaw, yaw - 0.1f, 1e-6);
    CHECK_NEAR(orbit.pitch, 1.5f, 1e-6);  // never over the top
    orbit_zoom(orbit, 1);
    CHECK_NEAR(orbit.distance, orbit.fit * 0.85f, 1e-4);
    orbit_zoom(orbit, 100);
    CHECK_NEAR(orbit.distance, orbit.fit * 0.05f, 1e-4);  // the nearest
    orbit_zoom(orbit, -100);
    CHECK_NEAR(orbit.distance, orbit.fit * 8, 1e-3);  // the farthest
}

TEST(orbit_pan_moves_the_target_with_the_mouse) {
    Orbit orbit;
    orbit.yaw = 0;
    orbit.pitch = 0;
    orbit.distance = 10;
    float metresPerPixel = 2 * 10 * tanf(kOrbitFov / 2) / 100;
    orbit_pan(orbit, 10, 0, 100);  // drag right: the model follows the mouse, the camera goes left
    CHECK_NEAR(orbit.target.x, -10 * metresPerPixel, 1e-5);
    CHECK_NEAR(orbit.target.y, 0, 1e-5);
    orbit_pan(orbit, 0, 10, 100);  // drag down: the camera goes up
    CHECK_NEAR(orbit.target.y, 10 * metresPerPixel, 1e-5);
}

TEST(collision_files_parse_with_face_names) {
    std::vector<uint8_t> vertices, indices;
    square_files(vertices, indices);
    CollisionMesh mesh;
    CHECK(parse_collision(vertices, indices, face_file({"coll_metal", "coll_wood"}, {1, 0}), mesh));
    CHECK_EQ(mesh.positions.size(), 4u);
    CHECK_EQ(mesh.indices.size(), 6u);
    CHECK(mesh.faces == (std::vector<uint16_t>{1, 0}));
    CHECK(mesh.faceNames == (std::vector<std::string>{"coll_metal", "coll_wood"}));
    CHECK(parse_collision(vertices, indices, {}, mesh));  // no face file: face 0, no names
    CHECK(mesh.faces == (std::vector<uint16_t>{0, 0}));
    CHECK(mesh.faceNames.empty());
    CHECK(parse_collision(vertices, indices, face_file({"coll_metal"}, {0, 7}), mesh));
    CHECK_EQ(mesh.faces[1], 0);  // a face without a name counts as the first
    uint32_t outside[3] = {0, 1, 9};
    CHECK(!parse_collision(vertices, chunk(26, outside, sizeof outside), {}, mesh));  // a missing point
    CHECK(mesh.positions.empty());
    CHECK(!parse_collision({}, indices, {}, mesh));
}

TEST(model_info_reads_lods_materials_and_surface_types) {
    Vfs vfs;
    std::string base = "models/test/box.model/";
    bc::Node lods =
        table("lod_hierrarchy", {table("LOD0", {array("surfaces", {text_field("", "s0"), text_field("", "s1")})}),
                                 table("LOD1", {array("surfaces", {text_field("", "lod1_s0")})})});
    bc::Node materials = table("material_settings", {table("s0", {text_field("material_name", "mat/a")}),
                                                     table("s1", {text_field("material_name", "mat/b")}),
                                                     table("lod1_s0", {text_field("material_name", "mat/a")})});
    bc::Node gameMaterials =
        table("game_material_settings", {table("coll_metal", {text_field("game_material_name", "metal_car")}),
                                         table("coll_wood", {text_field("game_material_name", "")})});
    vfs.mem[base + "settings"] = bc::dump(table("", {lods, materials, gameMaterials}));
    vfs.mem[base + "render/s0/export_properties"] =
        bc::dump(table("", {table("source", {int_field("primitives", 12)})}));
    vfs.mem[base + "render/lod1_s0/export_properties"] =
        bc::dump(table("", {table("source", {int_field("primitives", 3)})}));
    square_files(vfs.mem[base + "collision/vertices"], vfs.mem[base + "collision/indices"]);
    vfs.mem[base + "collision/face_data"] = face_file({"coll_metal", "coll_wood"}, {0, 1});
    ModelInfo info;
    model_info_start(info, vfs, "test/box");
    CHECK_EQ(info.lods.size(), 2u);
    CHECK(info.materials == (std::vector<std::string>{"mat/a", "mat/b"}));
    CHECK(!info.done);
    CHECK(model_info_step(info, vfs, deadline_in(60000)));
    CHECK_EQ(info.lods[0].triangles, 12);  // s1 has no export properties: counted as none
    CHECK_EQ(info.lods[1].triangles, 3);
    CHECK(info.faceTypes == (std::vector<std::string>{"metal_car", "wood"}));  // no game material: the face name
    CHECK_EQ(info.typeTriangles["metal_car"], 1);
    CHECK_EQ(info.typeTriangles["wood"], 1);
    model_info_start(info, vfs, "test/missing");
    CHECK(info.lods.empty());
    CHECK(model_info_step(info, vfs, deadline_in(60000)));  // nothing to read: done at once
    CHECK(info.typeTriangles.empty());
}

TEST(texture_memory_and_surface_colours) {
    CHECK_EQ(texture_memory(1024, 1024, "DXT1"), 699050u);  // half a byte per pixel, a third more for the mips
    CHECK_EQ(texture_memory(1024, 1024, "DXT5"), 1398101u);
    CHECK_EQ(texture_memory(1024, 1024, "RGBA"), 5592405u);
    CHECK_EQ(texture_memory(0, 0, "DXT1"), 0u);
    uint32_t metal = surface_colour("metal_car");
    CHECK_EQ(metal, surface_colour("metal_car"));
    CHECK_EQ(metal >> 24, 0xFFu);
    for (int shift = 0; shift < 24; shift += 8)
        CHECK(((metal >> shift) & 0xFF) >= 70);  // light: never black
    CHECK(surface_colour("wood") != metal);
}

TEST(map_uses_collect_models_and_keep_them_in_a_cache_text) {
    bc::Node visuals =
        array("render_visuals",
              {table("", {text_field("model_name", "props/b")}), table("", {text_field("model_name", "props/a")}),
               table("", {text_field("model_name", "props/a")}), table("", {text_field("model_name", "")})});
    bc::Node project = table("", {visuals, table("collision_objects", {})});
    CHECK(placed_models(project) == (std::set<std::string>{"props/a", "props/b"}));
    std::map<std::string, MapEntry> entries;
    entries["level_01/day"] = {0x1234, {"props/a", "props/b"}};
    entries["level_02/night"] = {7, {}};
    std::map<std::string, MapEntry> back = parse_map_uses(map_uses_text(entries));
    CHECK_EQ(back.size(), 2u);
    CHECK_EQ(back["level_01/day"].stamp, 0x1234u);
    CHECK(back["level_01/day"].models == entries["level_01/day"].models);
    CHECK(back["level_02/night"].models.empty());
    CHECK(parse_map_uses("# another file\nlevel\t1\ta\n").empty());
}

TEST(map_use_index_reads_projects_on_its_thread_and_from_its_cache) {
    auto project_of = [](std::vector<std::string> models) {
        std::vector<bc::Node> objects;
        for (const std::string& model : models)
            objects.push_back(table("", {text_field("model_name", model)}));
        return bc::dump(table("", {array("render_visuals", objects)}));
    };
    std::vector<uint8_t> first = project_of({"props/a", "props/b"}), second = project_of({"props/a"});
    std::vector<uint8_t> archive = first;  // a file standing in for an archive: the two projects one after the other
    archive.insert(archive.end(), second.begin(), second.end());
    fs::path archiveFile = test::scratch() / "map_uses" / "resources.00.db";
    write_bytes(archiveFile, archive);
    fs::path cacheFile = test::scratch() / "map_uses" / "cache" / "map_uses.tsv";
    std::vector<MapSource> maps{{"map/one", 0, 0, first.size()}, {"map/two", 0, first.size(), second.size()}};
    auto wait_ready = [](const MapUseIndex& index) {
        for (int tries = 0; tries < 500 && !index.ready(); tries++)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return index.ready();
    };
    MapUseIndex index;
    CHECK(!index.started_for(1));
    index.start(1, maps, {archiveFile}, cacheFile);
    CHECK(index.started_for(1));
    CHECK(wait_ready(index));
    CHECK_EQ(index.maps_read(), 2);
    CHECK(index.maps_placing("props/a") == (std::vector<std::string>{"map/one", "map/two"}));
    CHECK(index.maps_placing("props/b") == std::vector<std::string>{"map/one"});
    CHECK(index.maps_placing("props/none").empty());
    CHECK(fs::exists(cacheFile));
    // A second start takes unchanged maps from the cache file: the archive's bytes are not read again.
    write_bytes(archiveFile, std::vector<uint8_t>(archive.size(), 0));
    MapUseIndex again;
    again.start(2, maps, {archiveFile}, cacheFile);
    CHECK(wait_ready(again));
    CHECK(again.maps_placing("props/b") == std::vector<std::string>{"map/one"});
    again.stop();
    CHECK(!again.ready());
    CHECK(again.maps_placing("props/b").empty());
}
