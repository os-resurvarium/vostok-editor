#include "core/nodes.h"

bool getv(const bc::Node* object, const char* key, float* out, int count) {
    const bc::Node* field = object ? object->child(key) : nullptr;
    if (!field || !field->vec() || field->float_count() < count)
        return false;
    memcpy(out, field->floats(), 4 * count);
    return true;
}
// The game turns sky_tint, clouds_tint, fog_tint and light_shaft_color from gamma 2.2 to linear when it loads them
// (sun_tint and the grading vectors stay as written); this does the same to one colour.
void gamma3(float* colour) {
    for (int channel = 0; channel < 3; channel++)
        colour[channel] = powf(std::max(colour[channel], 0.f), 2.2f);
}
void setv(bc::Node* object, const char* key, const float* values, int count) {
    bc::Node* field = object ? object->child(key) : nullptr;
    if (field && field->vec() && field->float_count() >= count)
        memcpy(field->floats(), values, 4 * count);
}
bc::Node new_text_field(const char* name, const std::string& text) {
    bc::Node field;
    field.name = name;
    field.type = bc::STRING;
    field.set_text(text);
    return field;
}
bc::Node new_vector_field(const char* name, float x, float y, float z) {
    bc::Node field;
    field.name = name;
    field.type = bc::F3;
    field.data.resize(12);
    field.floats()[0] = x;
    field.floats()[1] = y;
    field.floats()[2] = z;
    field.count = 12;
    return field;
}
bc::Node new_bool_field(const char* name, bool value) {
    bc::Node field;
    field.name = name;
    field.type = bc::BOOL;
    field.val = value ? 1 : 0;
    field.count = 4;
    return field;
}
bc::Node new_int_field(const char* name, uint32_t value) {
    bc::Node field;
    field.name = name;
    field.type = bc::INT;
    field.val = value;
    field.count = 4;
    return field;
}
std::string gets(const bc::Node* object, const char* key) {
    const bc::Node* field = object ? object->child(key) : nullptr;
    return field ? field->text() : "";
}
float getf(const bc::Node* object, const char* key, float def) {
    const bc::Node* field = object ? object->child(key) : nullptr;
    if (!field)
        return def;
    if (field->kind() == bc::BOOL)
        return field->val ? 1.f : 0.f;
    return (field->kind() == bc::FLOAT || field->kind() == bc::INT) ? field->as_float() : def;
}

// The game's world matrix: scale * Rx(-x) * Ry(-y) * Rz(-z) * translation (row vectors); angles in radians.
XMMATRIX rotation_of(const float angles[3]) {
    return XMMatrixRotationX(-angles[0]) * XMMatrixRotationY(-angles[1]) * XMMatrixRotationZ(-angles[2]);
}
// The inverse of rotation_of: the angles of a rotation matrix.
void euler_of(FXMMATRIX rotation, float angles[3]) {
    XMFLOAT3X3 matrix;
    XMStoreFloat3x3(&matrix, rotation);
    float angleY = asinf(std::clamp(-matrix._13, -1.f, 1.f)), angleX = atan2f(matrix._23, matrix._33),
          angleZ = atan2f(matrix._12, matrix._11);
    angles[0] = -angleX;
    angles[1] = -angleY;
    angles[2] = -angleZ;
}
// The angles of a rotation matrix like euler_of, but of the two angle sets that give the same turn, (x, y, z) and
// (x +- pi, pi - y, z +- pi), the one with small x / z: a turn about the up axis stays a pure yaw.
void euler_upright(FXMMATRIX rotation, float angles[3]) {
    euler_of(rotation, angles);
    if (fabsf(angles[0]) <= XM_PIDIV2 || fabsf(angles[2]) <= XM_PIDIV2)
        return;
    float flipped[3] = {angles[0] - copysignf(XM_PI, angles[0]), XM_PI - angles[1],
                        angles[2] - copysignf(XM_PI, angles[2])};
    if (flipped[1] > XM_PI)
        flipped[1] -= XM_2PI;
    XMFLOAT4X4 turnedMatrix, flippedMatrix;
    XMStoreFloat4x4(&turnedMatrix, rotation);
    XMStoreFloat4x4(&flippedMatrix, rotation_of(flipped));
    bool same = true;
    for (int row = 0; row < 4; row++)
        for (int column = 0; column < 4; column++)
            same &= fabsf(turnedMatrix.m[row][column] - flippedMatrix.m[row][column]) < 1e-4f;
    if (same)
        memcpy(angles, flipped, sizeof flipped);
}
XMMATRIX world_of(const bc::Node* object) {
    float position[3] = {0, 0, 0}, rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
    getv(object, "position", position);
    getv(object, "rotation", rotation);
    getv(object, "scale", scale);
    return XMMatrixScaling(scale[0], scale[1], scale[2]) * rotation_of(rotation) *
           XMMatrixTranslation(position[0], position[1], position[2]);
}
