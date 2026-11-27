#include "app/editor.h"
#include "core/common.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "render/renderer.h"
#include "tools/terrain_import.h"
#include "tools/terrain_paint.h"
#include "tools/terrain_sculpt.h"
#include "test.h"

namespace {
// Writes a terrain description into the scratch folder (beside a copy of the RAW fixture); returns its path.
fs::path description(const std::string& json) {
    fs::path folder = test::scratch();
    fs::copy_file(test::fixture("terrain.raw"), folder / "terrain.raw", fs::copy_options::overwrite_existing);
    fs::path file = folder / "terrain.json";
    std::ofstream(file, std::ios::binary) << json;
    return file;
}
// Reads a description and its heightmap; returns the error ("" when both read).
std::string read_terrain(const fs::path& file, TerrainSpec& spec, std::vector<float>& heights) {
    std::string err;
    if (terrain_spec(file, spec, err))
        terrain_heights(spec, heights, err);
    return err;
}
// A 2 x 2 picture: grey levels 0, 255 (top row), 255, 0 (bottom row) in every channel.
Img two_by_two() {
    Img image;
    image.width = 2;
    image.height = 2;
    for (int grey : {0, 255, 255, 0})
        for (int channel = 0; channel < 4; channel++)
            image.pixels.push_back((uint8_t)grey);
    return image;
}
}  // namespace

TEST(terrain_description_and_raw_heightmap) {
    TerrainSpec spec;
    std::vector<float> heights;
    CHECK_EQ(read_terrain(test::fixture("terrain.json"), spec, heights), std::string());
    CHECK_EQ(spec.columns, 3);
    CHECK_EQ(spec.rows, 2);
    CHECK_EQ(spec.size[0], 20.f);
    CHECK_EQ(spec.tile, 10.f);
    CHECK_EQ(spec.layers.size(), 1u);
    CHECK_EQ(spec.layers[0].name, std::string("grass"));
    CHECK_EQ(spec.layers[0].albedo, std::string("game:terrain/grass"));
    CHECK_EQ(spec.layers[0].tile, 4.f);
    // Big-endian samples 0, 16384, 32768 / 65535, 49152, 0 over the height range -5 .. 15 m.
    CHECK_EQ(heights.size(), 6u);
    CHECK_NEAR(heights[0], -5, 1e-5);
    CHECK_NEAR(heights[2], -5 + 20 * 32768 / 65535.0, 1e-4);
    CHECK_NEAR(heights[3], 15, 1e-5);
    CHECK_NEAR(heights[4], -5 + 20 * 49152 / 65535.0, 1e-4);
}

TEST(terrain_heightmap_flip_transpose_and_byte_order) {
    TerrainSpec flipped;
    std::vector<float> heights;
    CHECK_EQ(read_terrain(description(R"({"heightmap": "terrain.raw", "columns": 3, "rows": 2, "big_endian": true,
        "flip_rows": true, "height": [0, 1]})"),
                          flipped, heights),
             std::string());
    CHECK_NEAR(heights[0], 1, 1e-6);  // the second row comes first
    TerrainSpec transposed;
    CHECK_EQ(read_terrain(description(R"({"heightmap": "terrain.raw", "columns": 3, "rows": 2, "big_endian": true,
        "transpose": true, "height": [0, 1]})"),
                          transposed, heights),
             std::string());
    CHECK_EQ(transposed.columns, 2);
    CHECK_EQ(transposed.rows, 3);
    CHECK_NEAR(heights[1], 1, 1e-6);  // sample (row 1, column 0) is now (row 0, column 1)
    TerrainSpec little;
    CHECK_EQ(read_terrain(description(R"({"heightmap": "terrain.raw", "columns": 3, "rows": 2, "height": [0, 1]})"),
                          little, heights),
             std::string());
    CHECK_NEAR(heights[1], 0x40 / 65535.0, 1e-6);  // 0x4000 read the other way round
}

TEST(terrain_description_errors) {
    TerrainSpec spec;
    std::vector<float> heights;
    CHECK(read_terrain(description("[1, 2"), spec, heights).find("not JSON") != std::string::npos);
    CHECK(read_terrain(description(R"({"size": [10, 10]})"), spec, heights).find("no heightmap") != std::string::npos);
    TerrainSpec negative;
    CHECK(read_terrain(description(R"({"heightmap": "terrain.raw", "size": [0, 10]})"), negative, heights)
              .find("positive") != std::string::npos);
    TerrainSpec wrongSize;
    CHECK(read_terrain(description(R"({"heightmap": "terrain.raw", "columns": 4, "rows": 4})"), wrongSize, heights)
              .find("columns x rows") != std::string::npos);
    TerrainSpec missing;
    CHECK(read_terrain(description(R"({"heightmap": "none.raw"})"), missing, heights).find("cannot open") !=
          std::string::npos);
    CHECK(read_terrain(test::scratch() / "absent.json", spec, heights).find("cannot open") != std::string::npos);
}

TEST(ground_files_parse_and_keep_their_direction_format) {
    // A ground mesh: the importer writes one, the sculpt tool reads it back through the overlay.
    auto editor = std::make_unique<Editor>();
    auto renderer = std::make_unique<Renderer>();
    editor->settings.overlay = test::scratch() / "overlay";
    editor->vfs.overlay = editor->settings.overlay;
    std::string err;
    CHECK(editor->vfs.open(test::fixture("game"), err));
    bool ok = false;
    imp_run(*editor, *renderer, test::fixture("cube.obj"), "test/ground", ImpOptions(), ok);
    CHECK(ok);

    TerrFile render;
    CHECK(terr_parse(editor->vfs, "models/test/ground.model/render/painted/converted_model", render));
    CHECK(render.render);
    CHECK(!render.bytes);  // 0.69's packed float directions
    CHECK_EQ(render.vertexCount, 24u);
    CHECK_EQ(render.stride, 28u);
    CHECK_EQ(render.indexCount, 36u);
    CHECK_EQ(render.indexBytes, 2u);
    CHECK(render.boundsOffset > 0);
    CHECK(editor->vfs.mem.count(render.path));  // loaded into memory for editing
    TerrFile collision;
    CHECK(terr_parse(editor->vfs, "models/test/ground.model/collision/vertices", collision));
    CHECK(!collision.render);
    CHECK_EQ(collision.vertexCount, 8u);
    CHECK_EQ(collision.stride, 12u);
    TerrFile other;
    CHECK(!terr_parse(editor->vfs, "models/test/ground.model/settings", other));
    CHECK(!terr_parse(editor->vfs, "models/none.model/collision/vertices", other));

    // Directions written in either form read back within the packing's precision.
    const float direction[3] = {0.6f, 0.8f, 0.f};
    for (bool bytes : {false, true}) {
        TerrFile file = render;
        file.bytes = bytes;
        uint8_t vertex[28] = {};
        for (int which = 0; which < 3; which++) {
            terr_set_dir(file, vertex, which, direction);
            float back[3];
            terr_dir(file, vertex, which, back);
            for (int axis = 0; axis < 3; axis++)
                CHECK_NEAR(back[axis], direction[axis], 0.02);
        }
    }
}

TEST(picture_sampling_blends_and_wraps) {
    Img image = two_by_two();
    CHECK_NEAR(terrain_sample(image, 0.25f, 0.25f, 0, false), 0, 1e-6);  // a pixel's centre
    CHECK_NEAR(terrain_sample(image, 0.75f, 0.25f, 2, false), 1, 1e-6);
    CHECK_NEAR(terrain_sample(image, 0.5f, 0.5f, 1, false), 0.5, 1e-6);  // between all four
    CHECK_NEAR(terrain_sample(image, 0.f, 0.25f, 0, false), 0, 1e-6);    // clamped at the edge
    CHECK_NEAR(terrain_sample(image, 0.f, 0.25f, 0, true), 0.5, 1e-6);   // wrapped: half the far pixel
    CHECK_EQ(terrain_sample(Img(), 0.5f, 0.5f, 0, false), 0.f);
    float mean[3];
    paint_mean(image, mean);
    CHECK_NEAR(mean[0], 0.5, 1e-6);
    paint_mean(Img(), mean);
    CHECK_EQ(mean[1], 0.5f);
}

TEST(paint_noise_fields_and_erosion) {
    // Noise: in 0..1, the same for the same seed, different for another.
    for (int step = 0; step < 50; step++) {
        float value = paint_fbm(step * 0.37f, step * 0.11f, 3);
        CHECK(value >= 0 && value <= 1);
        CHECK_EQ(value, paint_fbm(step * 0.37f, step * 0.11f, 3));
    }
    CHECK(paint_fbm(1.3f, 2.7f, 1) != paint_fbm(1.3f, 2.7f, 2));
    // A plane rising 1 m per metre along x: 45 degrees, no curvature away from the edges, water runs to the low edge.
    const int columns = 40;
    const int rows = 40;
    std::vector<float> plane((size_t)columns * rows);
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++)
            plane[(size_t)row * columns + column] = (float)column;
    TerrainFields fields;
    paint_fields(plane, columns, rows, 1, 1, fields);
    CHECK_NEAR(fields.slope[20 * columns + 20], 45, 1e-3);
    CHECK_NEAR(fields.convex[20 * columns + 20], 0, 1e-4);
    CHECK(fields.flow[2 * columns] > fields.flow[2 * columns + columns - 1]);
    CHECK_NEAR(paint_field_at(plane, columns, rows, 2.5f, 1.f), 2.5, 1e-6);
    CHECK_NEAR(paint_field_at(plane, columns, rows, 99.f, 1.f), columns - 1, 1e-6);  // clamped
    CHECK_EQ(paint_field_at({}, columns, rows, 1.f, 1.f), 0.f);
    // Erosion: the same seed gives the same ground; the sediment record matches the change of height.
    std::vector<float> first = plane;
    std::vector<float> second = plane;
    std::vector<float> sedimentFirst;
    std::vector<float> sedimentSecond;
    paint_erode(first, columns, rows, 1, 40, 9, sedimentFirst);
    paint_erode(second, columns, rows, 1, 40, 9, sedimentSecond);
    CHECK(first == second);
    CHECK(first != plane);
    for (size_t sample = 0; sample < plane.size(); sample++)
        CHECK_NEAR(first[sample] - plane[sample], sedimentFirst[sample], 1e-4);
}

TEST(paint_rule_bands) {
    TerrainRule rule;
    rule.noiseAmount = 0;
    rule.slope[0] = 10;
    rule.slope[1] = 30;
    CHECK_EQ(paint_rule_weight(rule, 0, 0, 0, 5, 20, 0, 0.5f, 0), 1.f);
    CHECK_EQ(paint_rule_weight(rule, 0, 0, 0, 5, 40, 0, 0.5f, 0), 0.f);
    rule.slope[2] = 10;  // a soft edge: half way through the ramp, half the weight
    CHECK_NEAR(paint_rule_weight(rule, 0, 0, 0, 5, 35, 0, 0.5f, 0), 0.5, 1e-6);
    rule.strength = 0.25f;
    CHECK_NEAR(paint_rule_weight(rule, 0, 0, 0, 5, 20, 0, 0.5f, 0), 0.25, 1e-6);
}

TEST(game_texture_dxt1_decodes) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    Img image;
    CHECK(paint_game_texture(vfs, "test/two_blocks", image));
    CHECK_EQ(image.width, 8);
    CHECK_EQ(image.height, 4);
    // BGRA: block 1 red at the top left, black at the top right; block 2 green.
    auto pixel = [&](int column, int row) {
        return &image.pixels[((size_t)row * image.width + column) * 4];
    };
    CHECK(pixel(0, 0)[2] == 255 && pixel(0, 0)[0] == 0);
    CHECK(pixel(3, 0)[0] == 0 && pixel(3, 0)[2] == 0);
    CHECK(pixel(3, 3)[2] == 255);
    CHECK(pixel(6, 2)[1] == 255 && pixel(6, 2)[2] == 0);
    CHECK(!paint_game_texture(vfs, "test/missing", image));
}
