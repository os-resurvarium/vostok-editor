#include "core/common.h"
#include "core/nodes.h"
#include "test.h"
#include "tools/pivot.h"

namespace {
// Model bounds 0 0 0 .. 4 2 6: the origin at a corner, as shipped models often have it far from their middle.
PivotPart corner_box(XMFLOAT3 at, float yaw, float size) {
    PivotPart part;
    part.position[0] = at.x;
    part.position[1] = at.y;
    part.position[2] = at.z;
    part.rotation[1] = yaw;
    part.scale[0] = part.scale[1] = part.scale[2] = size;
    part.hasBounds = true;
    part.boundsMin = {0, 0, 0};
    part.boundsMax = {4, 2, 6};
    return part;
}
PivotPart turned(const PivotPart& start, XMFLOAT3 pivot, FXMMATRIX turn, float scaleMul, int scaleAxis) {
    PivotPart part = start;
    XMFLOAT3 axis{};
    if (scaleAxis >= 0) {
        XMFLOAT3 local{scaleAxis == 0 ? 1.f : 0.f, scaleAxis == 1 ? 1.f : 0.f, scaleAxis == 2 ? 1.f : 0.f};
        XMStoreFloat3(&axis, XMVector3TransformNormal(XMLoadFloat3(&local), rotation_of(start.rotation)));
    }
    XMFLOAT3 position = position_about_pivot({start.position[0], start.position[1], start.position[2]}, pivot, turn,
                                             scaleMul, scaleAxis < 0 ? nullptr : &axis, {0, 0, 0});
    part.position[0] = position.x;
    part.position[1] = position.y;
    part.position[2] = position.z;
    euler_upright(rotation_of(start.rotation) * turn, part.rotation);
    if (scaleAxis < 0)
        for (float& size : part.scale)
            size *= scaleMul;
    else
        part.scale[scaleAxis] *= scaleMul;
    return part;
}
}  // namespace

TEST(pivot_model_centre_follows_the_objects_turn_and_size) {
    // Turned 90 degrees (the game's rotation: Ry(-yaw)), the local middle 2 1 3 goes to -3 1 2.
    XMFLOAT3 centre = model_centre(corner_box({10, 0, 5}, XM_PIDIV2, 1));
    CHECK_NEAR(centre.x, 7, 1e-5);
    CHECK_NEAR(centre.y, 1, 1e-5);
    CHECK_NEAR(centre.z, 7, 1e-5);
    centre = model_centre(corner_box({10, 0, 5}, XM_PIDIV2, 2));  // twice the size: the middle twice as far
    CHECK_NEAR(centre.x, 4, 1e-5);
    CHECK_NEAR(centre.y, 2, 1e-5);
    CHECK_NEAR(centre.z, 9, 1e-5);
    PivotPart sound;  // no model: its position
    sound.position[0] = 3;
    sound.position[1] = 4;
    sound.position[2] = 5;
    centre = model_centre(sound);
    CHECK(centre.x == 3 && centre.y == 4 && centre.z == 5);
}

TEST(pivot_turn_and_scale_about_the_centre_keep_the_centre) {
    PivotPart start = corner_box({10, 2, -5}, 0.4f, 1.5f);
    start.rotation[0] = 0.2f;  // tilted as well: the turns about every axis
    XMFLOAT3 pivot = selection_pivot({start}, false);
    XMMATRIX turns[] = {XMMatrixRotationY(XM_PIDIV2), XMMatrixRotationX(0.7f), XMMatrixRotationZ(-1.1f)};
    for (const XMMATRIX& turn : turns) {
        XMFLOAT3 after = model_centre(turned(start, pivot, turn, 1, -1));
        CHECK_NEAR(after.x, pivot.x, 1e-4);
        CHECK_NEAR(after.y, pivot.y, 1e-4);
        CHECK_NEAR(after.z, pivot.z, 1e-4);
    }
    for (int axis = -1; axis < 3; axis++) {  // uniform, then along each local axis
        XMFLOAT3 after = model_centre(turned(start, pivot, XMMatrixIdentity(), 1.8f, axis));
        CHECK_NEAR(after.x, pivot.x, 1e-4);
        CHECK_NEAR(after.y, pivot.y, 1e-4);
        CHECK_NEAR(after.z, pivot.z, 1e-4);
    }
}

TEST(pivot_at_the_origin_turns_about_the_position) {
    PivotPart start = corner_box({10, 2, -5}, 0.4f, 1);
    XMFLOAT3 pivot = selection_pivot({start}, true);
    CHECK(pivot.x == 10 && pivot.y == 2 && pivot.z == -5);
    PivotPart after = turned(start, pivot, XMMatrixRotationY(1), 1.5f, -1);
    CHECK(after.position[0] == 10 && after.position[1] == 2 && after.position[2] == -5);
    XMFLOAT3 before = model_centre(start), moved = model_centre(after);
    CHECK(fabsf(moved.x - before.x) + fabsf(moved.z - before.z) > 1);  // the middle swings round the origin
}

TEST(pivot_of_a_group_is_the_middle_of_its_box_or_the_mean_of_its_positions) {
    // Two boxes side by side (x 0..4 and 10..14, y 0..2, z 0..6) and a marker without a model at 0 8 -4.
    PivotPart first = corner_box({0, 0, 0}, 0, 1);
    PivotPart second = corner_box({10, 0, 0}, 0, 1);
    PivotPart marker;
    marker.position[1] = 8;
    marker.position[2] = -4;
    XMFLOAT3 centre = selection_pivot({first, second, marker}, false);
    CHECK_NEAR(centre.x, 7, 1e-5);
    CHECK_NEAR(centre.y, 4, 1e-5);
    CHECK_NEAR(centre.z, 1, 1e-5);
    XMFLOAT3 origins = selection_pivot({first, second, marker}, true);
    CHECK_NEAR(origins.x, 10 / 3.f, 1e-5);
    CHECK_NEAR(origins.y, 8 / 3.f, 1e-5);
    CHECK_NEAR(origins.z, -4 / 3.f, 1e-5);
    // Turned 90 degrees about the group's centre, the box around the group keeps its middle.
    PivotPart turnedFirst = turned(first, centre, XMMatrixRotationY(XM_PIDIV2), 1, -1);
    PivotPart turnedSecond = turned(second, centre, XMMatrixRotationY(XM_PIDIV2), 1, -1);
    PivotPart turnedMarker = turned(marker, centre, XMMatrixRotationY(XM_PIDIV2), 1, -1);
    // (Within 5 mm: a quarter turn stored as Euler angles reads its yaw back through asin near 1, to about 1e-3.)
    XMFLOAT3 after = selection_pivot({turnedFirst, turnedSecond, turnedMarker}, false);
    CHECK_NEAR(after.x, centre.x, 5e-3);
    CHECK_NEAR(after.y, centre.y, 5e-3);
    CHECK_NEAR(after.z, centre.z, 5e-3);
    CHECK(selection_pivot({}, false).x == 0);
}
