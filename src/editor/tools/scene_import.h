// Scene import: a glTF or FBX scene into game models and placed objects.
#pragma once
#include "core/common.h"
#include "game/imported_model.h"

// A 4 x 4 transform in doubles, column vectors (p' = M p), stored column major like glTF.
struct M4d {
    double cells[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    M4d operator*(const M4d& other) const {
        M4d result;
        for (int column = 0; column < 4; column++)
            for (int row = 0; row < 4; row++) {
                double sum = 0;
                for (int inner = 0; inner < 4; inner++)
                    sum += cells[inner * 4 + row] * other.cells[column * 4 + inner];
                result.cells[column * 4 + row] = sum;
            }
        return result;
    }
    void point(const double* in, float* out) const {
        for (int row = 0; row < 3; row++)
            out[row] = (float)(cells[row] * in[0] + cells[4 + row] * in[1] + cells[8 + row] * in[2] + cells[12 + row]);
    }
    // Normals turn with the inverse-transpose of the 3x3 part so they stay perpendicular under non-uniform scale.
    void normal(const double* in, float* out) const {
        auto cross = [](const double* left, const double* right, double* result) {
            result[0] = left[1] * right[2] - left[2] * right[1];
            result[1] = left[2] * right[0] - left[0] * right[2];
            result[2] = left[0] * right[1] - left[1] * right[0];
        };
        double crossYZ[3], crossZX[3], crossXY[3];
        cross(&cells[4], &cells[8], crossYZ);
        cross(&cells[8], &cells[0], crossZX);
        cross(&cells[0], &cells[4], crossXY);
        double determinant = cells[0] * crossYZ[0] + cells[1] * crossYZ[1] + cells[2] * crossYZ[2];
        double sign = determinant < 0 ? -1 : 1;
        double turned[3];
        for (int row = 0; row < 3; row++)
            turned[row] = sign * (crossYZ[row] * in[0] + crossZX[row] * in[1] + crossXY[row] * in[2]);
        double length = sqrt(turned[0] * turned[0] + turned[1] * turned[1] + turned[2] * turned[2]);
        for (int row = 0; row < 3; row++)
            out[row] = (float)(length > 1e-20 ? turned[row] / length : 0);
    }
    static M4d translate(double moveX, double moveY, double moveZ) {
        M4d result;
        result.cells[12] = moveX;
        result.cells[13] = moveY;
        result.cells[14] = moveZ;
        return result;
    }
    static M4d scale(double scaleX, double scaleY, double scaleZ) {
        M4d result;
        result.cells[0] = scaleX;
        result.cells[5] = scaleY;
        result.cells[10] = scaleZ;
        return result;
    }
    static M4d rot(int axis, double rad) {
        M4d result;
        double cosine = cos(rad);
        double sine = sin(rad);
        int first = (axis + 1) % 3;
        int second = (axis + 2) % 3;
        result.cells[first * 4 + first] = cosine;
        result.cells[second * 4 + second] = cosine;
        result.cells[first * 4 + second] = sine;
        result.cells[second * 4 + first] = -sine;
        return result;
    }
    // Applied x first, then y, then z.
    static M4d euler_xyz_deg(double degX, double degY, double degZ) {
        const double toRadians = 3.14159265358979323846 / 180;
        return rot(2, degZ * toRadians) * rot(1, degY * toRadians) * rot(0, degX * toRadians);
    }
};

// Each source mesh is kept once in its own space; an instance says where the scene puts it.
struct SceneInst {
    int mesh;
    M4d world;
    std::string node;
};

struct SceneDoc {
    std::vector<ImpScene> meshes;
    std::vector<std::string> meshNames;
    std::vector<SceneInst> inst;
    std::string err, note;
};

// LOD switches are fractions of the screen; the game multiplies them by its geometry quality factor 1 / 2 / 3.
struct SceneOptions {
    ImpOptions imp;
    float offset[3] = {0, 0, 0};
    SceneOptions() {
        imp.autoSurface = true;
        imp.maxTexture = 4096;
        imp.lodSwitch[0] = 0.2f;
        imp.lodSwitch[1] = 0.08f;
        imp.lodSwitch[2] = 0.04f;
    }
};

void scene_default_origin(Editor& editor, Renderer& renderer, float origin[3]);
std::string scene_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                         const SceneOptions& sceneOpt, bool place, bool& ok);
M4d scene_conversion(const ImpOptions& opt, bool inverse);
bool scene_decompose(const M4d& matrix, float position[3], float rotation[3], float scale[3]);
