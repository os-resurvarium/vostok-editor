#include "core/common.h"
#include "core/nodes.h"
#include "project/edits.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/models.h"
#include "test.h"
#include "test_nodes.h"
#include "tools/edit_tools.h"

using test::array;
using test::table;
using test::text_field;
using test::vector_field;

namespace {
// A placed object: its model name and transform (rotation in radians, uniform scale).
bc::Node placed(const std::string& model, XMFLOAT3 at, float yaw = 0) {
    return table("", {text_field("model_name", model), vector_field("position", {at.x, at.y, at.z}),
                      vector_field("rotation", {0, yaw, 0}), vector_field("scale", {1, 1, 1})});
}
XMFLOAT3 up_after(const float rotation[3]) {
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), rotation_of(rotation)));
    return up;
}
}  // namespace

TEST(stand_on_puts_the_lowest_point_on_the_surface) {
    Model box;
    box.bmin = {-1, -0.5f, -1};
    box.bmax = {1, 1.5f, 1};
    float position[3], rotation[3];
    stand_on(box, {2, 3, 4}, {0, 1, 0}, 0, 2, false, position, rotation);
    CHECK_NEAR(position[0], 2, 1e-5);
    CHECK_NEAR(position[1], 4, 1e-5);  // the bottom 0.5 m below the origin, scaled 2: lifted 1 m
    CHECK_NEAR(position[2], 4, 1e-5);
    CHECK_NEAR(rotation[0], 0, 1e-5);
    CHECK_NEAR(rotation[2], 0, 1e-5);
    stand_on(box, {0, 0, 0}, {0, 1, 0}, 0.5f, 1, false, position, rotation);
    CHECK_NEAR(rotation[1], 0.5f, 1e-5);
}

TEST(stand_on_aligns_to_the_surface_normal_only_when_asked) {
    Model box;
    box.bmin = {-1, -0.5f, -1};
    box.bmax = {1, 1.5f, 1};
    XMFLOAT3 slope;
    XMStoreFloat3(&slope, XMVector3Normalize(XMVectorSet(1, 1, 0, 0)));
    float position[3], rotation[3];
    stand_on(box, {0, 0, 0}, slope, 0.3f, 1, true, position, rotation);
    XMFLOAT3 up = up_after(rotation);
    CHECK_NEAR(up.x, slope.x, 1e-4);  // the model's up follows the normal
    CHECK_NEAR(up.y, slope.y, 1e-4);
    CHECK_NEAR(up.z, slope.z, 1e-4);
    CHECK_NEAR(position[0], slope.x * 0.5f, 1e-4);  // lifted along the normal by the bottom's depth
    CHECK_NEAR(position[1], slope.y * 0.5f, 1e-4);
    stand_on(box, {0, 0, 0}, slope, 0.3f, 1, false, position, rotation);
    up = up_after(rotation);
    CHECK_NEAR(up.y, 1, 1e-5);  // upright on the slope
}

TEST(replace_swaps_models_keeps_transforms_and_swaps_collision) {
    Project project;
    project.loaded = true;
    bc::Node visuals =
        array("render_visuals", {placed("props/old", {1, 2, 3}, 0.4f), placed("props/other", {5, 0, 0})});
    bc::Node collisions =
        array("collision_objects", {placed("resources/models/props/old.model/collision", {1, 2, 3}, 0.4f),
                                    placed("resources/models/x.model/walker_collision", {9, 9, 9})});
    project.root = table("", {visuals, collisions});
    CHECK(paired_collision(project, 0) == std::vector<int>{0});
    std::vector<Sel> objects{{L_VISUAL, 0}, {L_VISUAL, 1}, {L_RESPAWN, 0}, {L_COLLISION, 1}};
    ReplaceCount count = replace_in_project(project, objects, "props/new", {true, true}, true);
    CHECK_EQ(count.replaced, 2);
    CHECK_EQ(count.skipped, 2);  // a respawn point and a collision object: no mesh to swap
    const bc::Node* first = obj(project, L_VISUAL, 0);
    CHECK_EQ(gets(first, "model_name"), std::string("props/new"));
    float position[3], rotation[3];
    CHECK(getv(first, "position", position) && position[0] == 1 && position[1] == 2 && position[2] == 3);
    CHECK(getv(first, "rotation", rotation) && rotation[1] == 0.4f);
    CHECK_EQ(gets(obj(project, L_VISUAL, 1), "model_name"), std::string("props/new"));
    // The old pair went; the new model's two collision kinds came, at the mesh's transform; the mesh without
    // collision got none.
    const bc::Node* collisionList = list_node(project, L_COLLISION);
    CHECK_EQ(collisionList->kids.size(), 3u);
    CHECK_EQ(gets(&collisionList->kids[0], "model_name"), std::string("resources/models/x.model/walker_collision"));
    CHECK_EQ(gets(&collisionList->kids[1], "model_name"), std::string("resources/models/props/new.model/collision"));
    CHECK_EQ(gets(&collisionList->kids[2], "model_name"),
             std::string("resources/models/props/new.model/walker_collision"));
    CHECK(paired_collision(project, 0) == (std::vector<int>{1, 2}));
    CHECK(paired_collision(project, 1).empty());
    CHECK_EQ(object_model(&collisionList->kids[1]), std::string("props/new"));
}

TEST(replace_leaves_collision_alone_when_it_does_not_follow_the_mesh) {
    Project project;
    project.loaded = true;
    project.root =
        table("", {array("render_visuals", {placed("props/old", {1, 2, 3})}),
                   array("collision_objects", {placed("resources/models/props/old.model/collision", {1, 2, 3})})});
    ReplaceCount count = replace_in_project(project, {{L_VISUAL, 0}}, "props/new", {true, false}, false);
    CHECK_EQ(count.replaced, 1);
    CHECK_EQ(list_node(project, L_COLLISION)->kids.size(), 1u);
    CHECK_EQ(gets(&list_node(project, L_COLLISION)->kids[0], "model_name"),
             std::string("resources/models/props/old.model/collision"));
    float origin[3] = {0, 0, 0}, none[3] = {0, 0, 0}, unit[3] = {1, 1, 1};
    CHECK_EQ(add_collision_copies(project, "props/new", {false, false}, origin, none, unit), 0);
}
