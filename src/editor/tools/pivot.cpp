#include "tools/pivot.h"
#include "core/nodes.h"

// Must match world_of: scale, turn, then move (row vectors).
static XMMATRIX part_world(const PivotPart& part) {
    return XMMatrixScaling(part.scale[0], part.scale[1], part.scale[2]) * rotation_of(part.rotation) *
           XMMatrixTranslation(part.position[0], part.position[1], part.position[2]);
}

// The model's own bounds centre carried by the transform, so it stays on the model as the object turns.
XMFLOAT3 model_centre(const PivotPart& part) {
    if (!part.hasBounds)
        return {part.position[0], part.position[1], part.position[2]};
    XMVECTOR localCentre = (XMLoadFloat3(&part.boundsMin) + XMLoadFloat3(&part.boundsMax)) * 0.5f;
    XMFLOAT3 centre;
    XMStoreFloat3(&centre, XMVector3TransformCoord(localCentre, part_world(part)));
    return centre;
}

void selection_bounds(const std::vector<PivotPart>& parts, XMFLOAT3& low, XMFLOAT3& high) {
    XMVECTOR lowest = XMVectorReplicate(FLT_MAX);
    XMVECTOR highest = XMVectorReplicate(-FLT_MAX);
    for (const PivotPart& part : parts) {
        if (!part.hasBounds) {
            XMVECTOR position = XMVectorSet(part.position[0], part.position[1], part.position[2], 0);
            lowest = XMVectorMin(lowest, position);
            highest = XMVectorMax(highest, position);
            continue;
        }
        XMMATRIX world = part_world(part);
        for (int corner = 0; corner < 8; corner++) {
            XMVECTOR local = XMVectorSet(corner & 1 ? part.boundsMax.x : part.boundsMin.x,
                                         corner & 2 ? part.boundsMax.y : part.boundsMin.y,
                                         corner & 4 ? part.boundsMax.z : part.boundsMin.z, 1);
            XMVECTOR point = XMVector3TransformCoord(local, world);
            lowest = XMVectorMin(lowest, point);
            highest = XMVectorMax(highest, point);
        }
    }
    XMStoreFloat3(&low, lowest);
    XMStoreFloat3(&high, highest);
}

// atOrigin: the position (one object) or the positions' mean; else the model centre or the box middle.
XMFLOAT3 selection_pivot(const std::vector<PivotPart>& parts, bool atOrigin) {
    if (parts.empty())
        return {0, 0, 0};
    if (!atOrigin && parts.size() == 1)
        return model_centre(parts[0]);
    if (!atOrigin) {
        XMFLOAT3 low, high;
        selection_bounds(parts, low, high);
        return {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    }
    if (parts.size() == 1)
        return {parts[0].position[0], parts[0].position[1], parts[0].position[2]};
    float sum[3] = {0, 0, 0};
    for (const PivotPart& part : parts)
        for (int axis = 0; axis < 3; axis++)
            sum[axis] += part.position[axis];
    float count = (float)parts.size();
    return {sum[0] / count, sum[1] / count, sum[2] / count};
}

// scaleAxis: a unit world direction, or null for uniform scale. The object's own turn and size change with it
// (apply_held), so a point on the model at the pivot stays put.
XMFLOAT3 position_about_pivot(XMFLOAT3 start, XMFLOAT3 pivot, FXMMATRIX turn, float scaleMul, const XMFLOAT3* scaleAxis,
                              XMFLOAT3 move) {
    XMVECTOR pivotPoint = XMLoadFloat3(&pivot);
    XMVECTOR offset = XMLoadFloat3(&start) - pivotPoint;
    if (!scaleAxis)
        offset *= scaleMul;
    else {
        XMVECTOR axis = XMLoadFloat3(scaleAxis);
        offset += axis * XMVector3Dot(offset, axis) * (scaleMul - 1);
    }
    XMFLOAT3 position;
    XMStoreFloat3(&position, pivotPoint + XMVector3Transform(offset, turn) + XMLoadFloat3(&move));
    return position;
}
