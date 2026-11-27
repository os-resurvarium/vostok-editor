#pragma once
#include "core/common.h"

// Markers farther than this (m) cannot be clicked and are not drawn.
constexpr float kMarkerDist = 150;
#include "project/project.h"

struct Hit {
    int inst = -1;
    float distance = 1e30f;
    XMFLOAT3 point, normal{0, 1, 0};
};

Hit pick(Editor& editor, FXMVECTOR rayOrigin, FXMVECTOR rayDir, int skip_list = -1, int skip_index = -1,
         bool meshes_only = false, bool selecting = false);
bool is_ground_model(const std::string& name);
