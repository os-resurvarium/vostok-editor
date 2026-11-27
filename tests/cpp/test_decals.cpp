#include "core/common.h"
#include "game/decals.h"
#include "test.h"
#include "test_nodes.h"

using test::field;
using test::int_field;
using test::table;
using test::text_field;
using test::vector_field;

static bc::Node float_field(const std::string& name, float value) {
    bc::Node made = field(name, bc::FLOAT);
    made.set_float(value);
    return made;
}
static bc::Node flag_field(const std::string& name, bool on) {
    bc::Node made = field(name, bc::BOOL);
    made.val = on ? 1 : 0;
    return made;
}
// An int field as the game stores a negative one (type 0x1f, extra 255).
static bc::Node stored_int(const std::string& name, int value) {
    bc::Node made = field(name, bc::INT);
    made.set_int(value);
    return made;
}

TEST(decal_angles_read_from_u32_ints_and_floats) {
    bc::Node clip = stored_int("clip_angle", -90);
    CHECK_EQ(clip.val, 4294967206u);
    CHECK_EQ((int)clip.type, 0x1f);
    CHECK_EQ((int)clip.extra, 255);
    CHECK_EQ(field_degrees(&clip, 0), -90.f);
    bc::Node positive = stored_int("alpha_angle", 30);
    CHECK_EQ((int)positive.type, 0x10);
    CHECK_EQ((int)positive.extra, 0);
    CHECK_EQ(field_degrees(&positive, 0), 30.f);
    bc::Node fractional = float_field("clip_angle", 47.7f);
    CHECK_EQ(field_degrees(&fractional, 0), 47.7f);
    CHECK_EQ(field_degrees(nullptr, -90), -90.f);
    positive.set_int(-180);
    CHECK_EQ(positive.val, 4294967116u);
    CHECK_EQ(field_degrees(&positive, 0), -180.f);
}

TEST(decal_object_fields_and_the_loaders_defaults) {
    bc::Node object = table(
        "", {text_field("game_object_type", "decal"), text_field("decal_material", "decals/puddle_rust"),
             float_field("decal_width", 2.5f), int_field("decal_height", 3), float_field("decal_far_distance", 0.5f),
             stored_int("clip_angle", -90), int_field("draw_priority", 2),
             flag_field("projection_on_static_geometry", true), flag_field("projection_on_skeleton_geometry", false),
             flag_field("projection_on_terrain_geometry", false), vector_field("position", {4, 1, -2}),
             vector_field("rotation", {0, 1, 0})});
    Decal decal = read_decal(object);
    CHECK_EQ(decal.material, std::string("decals/puddle_rust"));
    CHECK_EQ(decal.width, 2.5f);
    CHECK_EQ(decal.height, 3.f);
    CHECK_EQ(decal.depth, 0.5f);
    CHECK_EQ(decal.clipAngle, -90.f);
    CHECK_EQ(decal.alphaAngle, -90.f);  // missing: the loader's default
    CHECK_EQ(decal.priority, 2);
    CHECK_EQ((int)decal.surfaces, (int)SURFACE_STATIC);  // the terrain flag never reaches the renderer
    CHECK_EQ(decal.position.x, 4.f);
    CHECK_EQ(decal.rotation.y, 1.f);
    Decal empty = read_decal(table("", {}));
    CHECK_EQ(empty.width, 1.f);
    CHECK_EQ(empty.depth, 1.f);
    CHECK_EQ((int)empty.surfaces, SURFACE_STATIC | SURFACE_SKELETON);  // foliage false by default
}

TEST(decal_box_reaches_from_its_position_along_local_z) {
    Decal decal;
    decal.width = 4;
    decal.height = 2;
    decal.depth = 1;
    decal.position = {10, 5, 0};
    decal.rotation = {-XM_PIDIV2, 0, 0};  // the projection axis straight down, as a floor decal
    XMFLOAT3 onSurface = decal_box_point(decal, {10, 4.5f, 0});
    CHECK_NEAR(onSurface.x, 0.f, 1e-5f);
    CHECK_NEAR(onSurface.y, 0.f, 1e-5f);
    CHECK_NEAR(onSurface.z, 0.f, 1e-5f);  // half the depth below the position: the box's middle
    CHECK(inside_decal_box(decal_box_point(decal, {11.9f, 4.1f, 0.9f})));
    CHECK(!inside_decal_box(decal_box_point(decal, {12.1f, 4.5f, 0})));  // beyond half the width
    CHECK(!inside_decal_box(decal_box_point(decal, {10, 5.1f, 0})));     // in front of the position
    CHECK(!inside_decal_box(decal_box_point(decal, {10, 3.9f, 0})));     // deeper than the depth
    CHECK(inside_decal_box(decal_box_point(decal, {10, 4.95f, 0})));
    decal.rotation = {0, 0, 0};
    decal.position = {0, 0, 0};
    XMFLOAT3 corner = decal_box_point(decal, {2, 1, 1});
    CHECK_NEAR(corner.x, 1.f, 1e-5f);
    CHECK_NEAR(corner.y, 1.f, 1e-5f);
    CHECK_NEAR(corner.z, 1.f, 1e-5f);
    XMFLOAT3 boundsMin, boundsMax;
    decal_bounds(decal, boundsMin, boundsMax);
    CHECK_NEAR(boundsMin.x, -2.f, 1e-5f);
    CHECK_NEAR(boundsMax.y, 1.f, 1e-5f);
    CHECK_NEAR(boundsMin.z, 0.f, 1e-5f);
    CHECK_NEAR(boundsMax.z, 1.f, 1e-5f);
}

TEST(decal_texture_runs_across_the_box_with_v_down_its_y) {
    XMFLOAT2 middle = decal_box_uv({0, 0, 0});
    CHECK_EQ(middle.x, 0.5f);
    CHECK_EQ(middle.y, 0.5f);
    XMFLOAT2 topLeft = decal_box_uv({-1, 1, 0.3f});
    CHECK_EQ(topLeft.x, 0.f);
    CHECK_EQ(topLeft.y, 0.f);
    XMFLOAT2 bottomRight = decal_box_uv({1, -1, -0.7f});
    CHECK_EQ(bottomRight.x, 1.f);
    CHECK_EQ(bottomRight.y, 1.f);
}

TEST(decal_fade_is_the_cosine_and_back_faces_get_nothing) {
    Decal decal;
    decal.clipAngle = 47.7f;
    decal.alphaAngle = 30;
    DecalCutoffs cutoffs = decal_cutoffs(decal);  // 0.69 draws with both at 0, whatever the angles
    CHECK_EQ(cutoffs.fadeStart, 0.f);
    CHECK_EQ(cutoffs.clipAbove, 0.f);
    CHECK_EQ(decal_fade(1, cutoffs), 1.f);
    CHECK_NEAR(decal_fade(0.5f, cutoffs), 0.5f, 1e-6f);
    CHECK_EQ(decal_fade(0.00005f, cutoffs), 0.f);
    CHECK_EQ(decal_fade(-0.5f, cutoffs), 0.f);
    DecalCutoffs designed{0.25f, 0.5f};  // the shader's formula with constants set
    CHECK_EQ(decal_fade(0.5f, designed), 0.f);
    CHECK_NEAR(decal_fade(0.75f, designed), 0.5f, 1e-6f);
    CHECK_EQ(decal_fade(1, designed), 0.75f);
}

TEST(decal_size_cull_and_draw_order) {
    Decal bullet;
    bullet.width = 0.07f;
    bullet.height = 0.07f;
    CHECK(!decal_too_small(bullet, {0, 0, 20}));
    CHECK(decal_too_small(bullet, {0, 0, 30}));
    Decal moss;
    moss.width = 2;
    moss.height = 2;
    CHECK(!decal_too_small(moss, {0, 0, 600}));
    CHECK(decal_too_small(moss, {0, 0, 800}));
    std::vector<std::pair<int, int>> order{{2, 0}, {0, 1}, {1, 2}, {0, 3}, {4, 4}};
    sort_by_priority(order);
    std::vector<int> objects;
    for (const auto& [priority, object] : order)
        objects.push_back(object);
    CHECK((objects == std::vector<int>{1, 3, 2, 0, 4}));
}
