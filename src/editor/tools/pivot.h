// The pivot a selection turns and scales about; pure maths (no project or renderer) so the unit tests check it.
#pragma once
#include "core/common.h"

// rotation in radians; hasBounds false: an object without a model.
struct PivotPart {
    float position[3] = {0, 0, 0}, rotation[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
    bool hasBounds = false;
    XMFLOAT3 boundsMin{}, boundsMax{};
};

XMFLOAT3 model_centre(const PivotPart& part);
XMFLOAT3 selection_pivot(const std::vector<PivotPart>& parts, bool atOrigin);
void selection_bounds(const std::vector<PivotPart>& parts, XMFLOAT3& low, XMFLOAT3& high);
XMFLOAT3 position_about_pivot(XMFLOAT3 start, XMFLOAT3 pivot, FXMMATRIX turn, float scaleMul, const XMFLOAT3* scaleAxis,
                              XMFLOAT3 move);
