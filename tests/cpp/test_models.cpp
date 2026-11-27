#include "app/editor.h"
#include "core/common.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "render/models.h"
#include "render/textures.h"
#include "render/renderer.h"
#include "test.h"

namespace {
struct Box {
    float low[3] = {1e30f, 1e30f, 1e30f};
    float high[3] = {-1e30f, -1e30f, -1e30f};
};
Box bounds(const ImpScene& scene) {
    Box box;
    for (const ImpSurf& surface : scene.surf)
        for (const ImpVert& vertex : surface.vertices)
            for (int axis = 0; axis < 3; axis++) {
                box.low[axis] = std::min(box.low[axis], vertex.position[axis]);
                box.high[axis] = std::max(box.high[axis], vertex.position[axis]);
            }
    return box;
}
fs::path scratch_file(const std::string& name, const std::string& text) {
    fs::path path = test::scratch() / name;
    std::ofstream(path, std::ios::binary) << text;
    return path;
}
std::vector<uint8_t> overlay_file(const Editor& editor, const std::string& path) {
    return test::read_file(editor.settings.overlay / fs::u8path(path));
}
std::unique_ptr<Editor> import_editor() {
    auto editor = std::make_unique<Editor>();
    editor->settings.overlay = test::scratch() / "overlay";
    editor->vfs.overlay = editor->settings.overlay;
    std::string err;
    CHECK(editor->vfs.open(test::fixture("game"), err));
    return editor;
}
std::string import_fixture(Editor& editor, const std::string& file, const std::string& name,
                           const ImpOptions& options = ImpOptions()) {
    auto renderer = std::make_unique<Renderer>();
    bool ok = false;
    std::string report = imp_run(editor, *renderer, test::fixture(file), name, options, ok);
    CHECK(ok);
    return report;
}
bc::Node model_settings(const Editor& editor, const std::string& name) {
    return bc::load(overlay_file(editor, "models/" + name + ".model/settings"));
}
std::vector<std::string> lod0_surfaces(const bc::Node& settings) {
    std::vector<std::string> names;
    if (const bc::Node* list = settings.get("lod_hierrarchy.LOD0.surfaces"))
        for (const bc::Node& entry : list->kids)
            names.push_back(entry.text());
    return names;
}
// A surface's converted_model, decoded as the renderer decodes it.
MeshData written_mesh(const Editor& editor, const std::string& model, const std::string& surface,
                      std::vector<uint8_t>& bytes) {
    bytes = overlay_file(editor, "models/" + model + ".model/render/" + surface + "/converted_model");
    MeshData mesh;
    CHECK(decode_mesh(bytes, false, mesh));
    return mesh;
}
float length3(const float* vector) {
    return sqrtf(vector[0] * vector[0] + vector[1] * vector[1] + vector[2] * vector[2]);
}
// How far the triangle starting at `corner` faces along its first vertex's normal (> 0: towards it).
float facing(const MeshData& mesh, size_t corner) {
    auto point = [&](size_t offset) {
        return XMLoadFloat3((const XMFLOAT3*)mesh.vertices[mesh.indices[corner + offset]].position);
    };
    XMVECTOR side = XMVector3Cross(XMVectorSubtract(point(1), point(0)), XMVectorSubtract(point(2), point(0)));
    XMVECTOR normal = XMLoadFloat3((const XMFLOAT3*)mesh.vertices[mesh.indices[corner]].normal);
    return XMVectorGetX(XMVector3Dot(side, normal));
}
}  // namespace

TEST(obj_reader_reads_the_cube_and_its_material) {
    ImpScene scene;
    imp_obj(test::fixture("cube.obj"), scene);
    CHECK_EQ(scene.err, std::string());
    CHECK_EQ(scene.surf.size(), 1u);
    const ImpSurf& surface = scene.surf[0];
    CHECK_EQ(surface.name, std::string("painted"));
    CHECK_EQ(surface.vertices.size(), 24u);  // 4 corners per face: each face has its own normal
    CHECK_EQ(surface.indices.size(), 36u);
    CHECK(surface.albedo.find("checker.tga") != std::string::npos);
    CHECK_NEAR(surface.color[0], 0.8, 1e-6);
    CHECK_NEAR(surface.color[2], 0.4, 1e-6);
    CHECK(surface.alphaAuto);
    // The face with relative (negative) indices is the +x face with its normal.
    int plusX = 0;
    for (const ImpVert& vertex : surface.vertices)
        if (vertex.position[0] == 1 && vertex.normal[0] == 1)
            plusX++;
    CHECK_EQ(plusX, 4);
    Box box = bounds(scene);
    CHECK_EQ(box.low[0], 0.f);
    CHECK_EQ(box.high[2], 1.f);
}

TEST(obj_reader_computes_missing_normals) {
    fs::path file = scratch_file("flat.obj", "v 0 0 0\nv 1 0 0\nv 0 0 -1\nf 1 2 3\n");
    ImpScene scene;
    imp_obj(file, scene);
    CHECK_EQ(scene.surf.size(), 1u);
    CHECK_EQ(scene.surf[0].name, std::string("default"));
    CHECK(scene.note.find("normals computed") != std::string::npos);
    for (const ImpVert& vertex : scene.surf[0].vertices)
        CHECK_NEAR(vertex.normal[1], 1.0, 1e-6);  // counter-clockwise seen from above: up
}

TEST(model_readers_report_missing_and_wrong_files) {
    ImpScene missing;
    imp_obj(test::scratch() / "none.obj", missing);
    CHECK_EQ(missing.err, std::string("cannot open the file"));
    ImpScene notJson;
    imp_gltf(scratch_file("bad.gltf", "{not json"), notJson);
    CHECK(notJson.err.find("not a glTF file") != std::string::npos);
    ImpScene draco;
    imp_gltf(scratch_file("draco.gltf", R"({"asset": {}, "extensionsRequired": ["KHR_draco_mesh_compression"]})"),
             draco);
    CHECK(draco.err.find("compressed glTF") != std::string::npos);
    ImpScene ascii;
    imp_fbx(scratch_file("ascii.fbx", "; FBX 7.4.0 project file\n"), ascii);
    CHECK(ascii.err.find("ASCII FBX") != std::string::npos);
    std::vector<uint8_t> fbx = test::read_file(test::fixture("scene.fbx"));
    fs::path cut = test::scratch() / "cut.fbx";
    std::ofstream(cut, std::ios::binary).write((const char*)fbx.data(), 300);
    ImpScene damaged;
    imp_fbx(cut, damaged);
    CHECK(!damaged.err.empty());
    CHECK(damaged.surf.empty());
}

TEST(gltf_and_glb_readers_agree) {
    for (const char* name : {"triangle.gltf", "triangle.glb"}) {
        ImpScene scene;
        imp_gltf(test::fixture(name), scene);
        CHECK_EQ(scene.err, std::string());
        CHECK_EQ(scene.surf.size(), 1u);
        if (scene.surf.size() != 1)
            continue;
        const ImpSurf& surface = scene.surf[0];
        CHECK_EQ(surface.name, std::string("Painted Metal"));
        CHECK_EQ(surface.vertices.size(), 6u);  // the triangle at the root and at its child node
        CHECK_EQ(surface.indices.size(), 6u);
        CHECK(surface.twoSided);
        CHECK(!surface.alphaTest);
        CHECK_NEAR(surface.color[1], 0.5, 1e-6);
        CHECK_NEAR(surface.color[2], 0.25, 1e-6);
        // The child node: translated 2 m up and scaled x2.
        Box box = bounds(scene);
        CHECK_NEAR(box.high[0], 2, 1e-6);
        CHECK_NEAR(box.high[1], 4, 1e-6);
        CHECK_NEAR(box.low[1], 0, 1e-6);
        for (const ImpVert& vertex : surface.vertices)
            CHECK_NEAR(vertex.normal[2], 1, 1e-6);
    }
}

TEST(fbx_reader_reads_units_axes_materials_and_compressed_arrays) {
    ImpScene scene;
    imp_fbx(test::fixture("scene.fbx"), scene);
    CHECK_EQ(scene.err, std::string());
    CHECK(scene.note.find("FBX 7400: 1 meshes, unit 1 cm, z up") != std::string::npos);
    CHECK_EQ(scene.surf.size(), 2u);
    if (scene.surf.size() != 2)
        return;
    // Polygon 0 (the floor quad, two triangles) uses material slot 0, polygon 1 (the wall triangle) slot 1.
    const ImpSurf& stone = scene.surf[0];
    const ImpSurf& wood = scene.surf[1];
    CHECK_EQ(stone.name, std::string("stone"));
    CHECK_EQ(wood.name, std::string("wood"));
    CHECK_EQ(stone.indices.size(), 6u);
    CHECK_EQ(stone.vertices.size(), 4u);
    CHECK_EQ(wood.indices.size(), 3u);
    CHECK_NEAR(stone.color[0], 0.5, 1e-6);
    CHECK_NEAR(stone.color[2], 0.125, 1e-6);
    // Centimetres to metres, z up to y up: 2 m wide, 1 m deep, the wall 0.5 m high; the floor faces up.
    Box box = bounds(scene);
    CHECK_NEAR(box.high[0] - box.low[0], 2, 1e-5);
    CHECK_NEAR(box.high[1] - box.low[1], 0.5, 1e-5);
    CHECK_NEAR(box.low[1], 0, 1e-5);
    CHECK_NEAR(box.high[2] - box.low[2], 1, 1e-5);
    for (const ImpVert& vertex : stone.vertices)
        CHECK_NEAR(vertex.normal[1], 1, 1e-5);
    // UVs come through their index list, v flipped (top-left origin).
    bool corner = false;
    for (const ImpVert& vertex : stone.vertices)
        corner = corner || (vertex.uv[0] == 1 && vertex.uv[1] == 0);
    CHECK(corner);
}

TEST(import_writes_a_model_the_renderer_reads_back) {
    std::unique_ptr<Editor> editor = import_editor();
    std::string report = import_fixture(*editor, "cube.obj", "test/cube");
    CHECK(report.rfind("model test/cube: 1 surfaces, 12 triangles, 24 vertices, 1 textures; size 1.00 x 1.00 x 1.00 m",
                       0) == 0);
    CHECK(report.find("collision: 12 triangles, surface types concrete") != std::string::npos);

    // The settings: the surface in LOD0 with its material; LOD2 took LOD1's (empty) shape; collision on.
    bc::Node settings = model_settings(*editor, "test/cube");
    CHECK(lod0_surfaces(settings) == std::vector<std::string>{"painted"});
    CHECK_EQ(settings.get("material_settings.painted.material_name")->text(), std::string("test/cube/painted"));
    CHECK(settings.get("lod_hierrarchy.LOD2.surfaces") && settings.get("lod_hierrarchy.LOD2.surfaces")->kids.empty());
    CHECK_EQ(settings.get("game_material_settings.coll_concrete.game_material_id")->as_int(), 19);
    CHECK_EQ(settings.get("collision_enabled")->val, 1u);

    // The mesh, decoded by the renderer: engine space (z mirrored), clockwise triangles facing their normals.
    std::vector<uint8_t> bytes;
    MeshData mesh = written_mesh(*editor, "test/cube", "painted", bytes);
    CHECK_EQ(mesh.vertices.size(), 24u);
    CHECK_EQ(mesh.indices.size(), 36u);
    CHECK_EQ(mesh.indexSize, 2u);
    for (const GpuVertex& vertex : mesh.vertices) {
        CHECK(vertex.position[2] <= 0 && vertex.position[2] >= -1);
        CHECK_NEAR(length3(vertex.normal), 1, 1e-3);
        CHECK_NEAR(length3(vertex.tangent), 1, 1e-3);
        CHECK(vertex.uv[0] == 0 || vertex.uv[0] == 1);
    }
    for (size_t corner = 0; corner + 2 < mesh.indices.size(); corner += 3)
        CHECK(facing(mesh, corner) > 0);

    bc::Node surfaceProperties =
        bc::load(overlay_file(*editor, "models/test/cube.model/render/painted/export_properties"));
    CHECK_EQ(surfaceProperties.get("bounding_box.min")->floats()[2], -1.f);
    CHECK_EQ(surfaceProperties.get("bounding_box.max")->floats()[1], 1.f);
    CHECK_EQ(surfaceProperties.get("source.vertices")->val, 24u);
    CHECK_EQ(surfaceProperties.get("source.primitives")->val, 12u);
    CHECK_EQ(surfaceProperties.get("source.mesh_name")->text(), std::string("painted"));
    bc::Node renderProperties = bc::load(overlay_file(*editor, "models/test/cube.model/render/export_properties"));
    CHECK_EQ(renderProperties.get("src_filename")->text(), std::string("imported"));

    // Collision: the corners welded (8), 12 triangles, one surface type; the walker copy alike.
    for (const char* folder : {"collision/", "walker_collision/"}) {
        std::string base = std::string("models/test/cube.model/") + folder;
        std::vector<uint8_t> vertices = overlay_file(*editor, base + "vertices");
        std::vector<uint8_t> indices = overlay_file(*editor, base + "indices");
        std::vector<uint8_t> faces = overlay_file(*editor, base + "face_data");
        CHECK_EQ(vertices.size(), 8u + 8 * 12);
        CHECK_EQ(rd32(vertices, 0), 25u);
        CHECK_EQ(rd32(indices, 4), 36u * 4);
        CHECK_EQ(rd32(faces, 0), 27u);
        CHECK(std::string(faces.begin() + 10, faces.begin() + 23) == "coll_concrete");
    }

    // The material names the written texture and keeps the MTL colour; the texture is a 4 x 4 DXT1 (opaque).
    bc::Node material = bc::load(overlay_file(*editor, "material_instances/test/cube/painted.material"));
    CHECK_EQ(material.get("material.g_stage.effect.t_albedo.value")->text(), std::string("test/cube/painted_albedo"));
    CHECK_EQ(material.get("material.g_stage.effect.use_t_albedo.value")->val, 1u);
    CHECK_NEAR(material.get("material.g_stage.effect.albedo_color.value")->floats()[1], 0.6, 1e-6);
    std::vector<uint8_t> dds = overlay_file(*editor, "textures/test/cube/painted_albedo.dds");
    CHECK_EQ(dds.size(), 128u + 8 + 1);  // one block and the closing byte
    if (dds.size() >= 128) {
        CHECK(!memcmp(dds.data(), "DDS ", 4));
        CHECK(!memcmp(&dds[84], "DXT1", 4));
        CHECK_EQ(rd32(dds, 12), 4u);
        CHECK_EQ(rd32(dds, 16), 4u);
    }
    bc::Node options = bc::load(overlay_file(*editor, "textures/test/cube/painted_albedo.options"));
    CHECK_EQ(options.get("options.format")->text(), std::string("DXT1"));
}

TEST(import_options_scale_and_no_collision) {
    std::unique_ptr<Editor> editor = import_editor();
    ImpOptions options;
    options.scale = 2;
    options.collision = false;
    std::string report = import_fixture(*editor, "cube.obj", "test/big_cube", options);
    CHECK(report.find("size 2.00 x 2.00 x 2.00 m") != std::string::npos);
    bc::Node settings = model_settings(*editor, "test/big_cube");
    CHECK_EQ(settings.get("collision_enabled")->val, 0u);
    CHECK(settings.get("game_material_settings")->kids.empty());
    CHECK(!fs::exists(editor->settings.overlay / "models/test/big_cube.model/collision"));
}

TEST(import_of_fbx_and_gltf_writes_every_surface) {
    std::unique_ptr<Editor> editor = import_editor();
    import_fixture(*editor, "scene.fbx", "test/floor");
    CHECK(lod0_surfaces(model_settings(*editor, "test/floor")) == (std::vector<std::string>{"stone", "wood"}));
    std::vector<uint8_t> bytes;
    CHECK_EQ(written_mesh(*editor, "test/floor", "stone", bytes).indices.size(), 6u);
    CHECK_EQ(written_mesh(*editor, "test/floor", "wood", bytes).indices.size(), 3u);
    import_fixture(*editor, "triangle.glb", "test/triangle");
    CHECK(lod0_surfaces(model_settings(*editor, "test/triangle")) == std::vector<std::string>{"painted_metal"});
    bc::Node material = bc::load(overlay_file(*editor, "material_instances/test/triangle/painted_metal.material"));
    CHECK_EQ(material.get("material.g_stage.two_sided.value")->val, 1u);
}

TEST(import_splits_surfaces_past_16_bit_indices) {
    // 23 334 separate triangles = 70 002 vertices: more than one 16-bit index buffer holds.
    std::ostringstream obj;
    const int triangles = 23334;
    for (int triangle = 0; triangle < triangles; triangle++)
        obj << "v " << triangle << " 0 0\nv " << triangle << " 1 0\nv " << triangle << " 0 1\n";
    for (int triangle = 0; triangle < triangles; triangle++)
        obj << "f " << 3 * triangle + 1 << ' ' << 3 * triangle + 2 << ' ' << 3 * triangle + 3 << '\n';
    fs::path file = scratch_file("many.obj", obj.str());
    std::unique_ptr<Editor> editor = import_editor();
    auto renderer = std::make_unique<Renderer>();
    bool ok = false;
    ImpOptions options;
    options.collision = false;
    imp_run(*editor, *renderer, file, "test/many", options, ok);
    CHECK(ok);
    std::vector<std::string> surfaces = lod0_surfaces(model_settings(*editor, "test/many"));
    CHECK(surfaces == (std::vector<std::string>{"default", "default_2"}));
    size_t vertexTotal = 0;
    for (const std::string& surface : surfaces) {
        std::vector<uint8_t> bytes;
        MeshData mesh = written_mesh(*editor, "test/many", surface, bytes);
        CHECK(mesh.vertices.size() <= 65535);
        vertexTotal += mesh.vertices.size();
    }
    CHECK_EQ(vertexTotal, 3u * triangles);
}

TEST(imported_names_are_safe_game_paths) {
    CHECK_EQ(imp_safe("Painted Metal!"), std::string("painted_metal_"));
    CHECK_EQ(imp_safe("__x"), std::string("x"));
    CHECK_EQ(imp_safe(""), std::string("surface"));
    CHECK_EQ(imp_safe(std::string(50, 'a')).size(), 40u);
}

TEST(mesh_decoder_refuses_damaged_files) {
    std::unique_ptr<Editor> editor = import_editor();
    import_fixture(*editor, "cube.obj", "test/cube");
    std::vector<uint8_t> bytes;
    written_mesh(*editor, "test/cube", "painted", bytes);
    MeshData mesh;
    CHECK(!decode_mesh({}, false, mesh));
    CHECK(!decode_mesh(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 100), false, mesh));  // chunk past the end
    std::vector<uint8_t> badIndex = bytes;
    size_t indexChunk = 8 + rd32(bytes, 4);  // the index chunk follows the vertex chunk
    uint16_t past = 24;
    memcpy(&badIndex[indexChunk + 12], &past, 2);
    CHECK(!decode_mesh(badIndex, false, mesh));
    std::vector<uint8_t> skinned = bytes;
    uint32_t skinChunk[2] = {5, 0};
    skinned.insert(skinned.end(), (uint8_t*)skinChunk, (uint8_t*)skinChunk + 8);
    CHECK(!decode_mesh(skinned, false, mesh));
}
