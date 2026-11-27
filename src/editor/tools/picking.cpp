#include "tools/picking.h"
#include "app/editor.h"
#include "project/project.h"
#include "project/visibility.h"
#include "render/models.h"

// Moller-Trumbore ray / triangle test.
static bool ray_tri(FXMVECTOR origin, FXMVECTOR dir, FXMVECTOR cornerA, GXMVECTOR cornerB, HXMVECTOR cornerC,
                    float& distance) {
    XMVECTOR edge1 = cornerB - cornerA, edge2 = cornerC - cornerA, pvec = XMVector3Cross(dir, edge2);
    float det = XMVectorGetX(XMVector3Dot(edge1, pvec));
    if (fabsf(det) < 1e-12f)
        return false;
    float inv = 1.f / det;
    XMVECTOR tvec = origin - cornerA;
    float baryU = XMVectorGetX(XMVector3Dot(tvec, pvec)) * inv;
    if (baryU < 0 || baryU > 1)
        return false;
    XMVECTOR qvec = XMVector3Cross(tvec, edge1);
    float baryV = XMVectorGetX(XMVector3Dot(dir, qvec)) * inv;
    if (baryV < 0 || baryU + baryV > 1)
        return false;
    distance = XMVectorGetX(XMVector3Dot(edge2, qvec)) * inv;
    return distance > 1e-4f;
}
// The ground lock skips these.
bool is_ground_model(const std::string& name) {
    return name.find("/terrain/") != std::string::npos || name.find("/background/") != std::string::npos;
}

// selecting: only what a click may select (not frozen, ground lock); else any surface shown (placing, dropping).
Hit pick(Editor& editor, FXMVECTOR rayOrigin, FXMVECTOR rayDir, int skip_list, int skip_index, bool meshes_only,
         bool selecting) {
    Hit hit;
    for (int index = 0; index < (int)editor.project.inst.size(); index++) {
        Inst& inst = editor.project.inst[index];
        if (!inst_shown(editor, inst) || (inst.list == skip_list && inst.index == skip_index))
            continue;
        if (meshes_only && (inst.list != L_VISUAL || !inst.model || inst.model->surfaces.empty()))
            continue;
        if (selecting && !inst_selectable(editor, inst))
            continue;
        float distance;
        BoundingBox box;
        BoundingBox::CreateFromPoints(box, XMLoadFloat3(&inst.wmin), XMLoadFloat3(&inst.wmax));
        if (!box.Intersects(rayOrigin, rayDir, distance) || distance > hit.distance)
            continue;
        if (inst.list != L_VISUAL && XMVectorGetX(XMVector3Length(XMLoadFloat3(&inst.pos) - rayOrigin)) > kMarkerDist)
            continue;
        if (inst.list != L_VISUAL || !inst.model || inst.model->surfaces.empty()) {
            hit = {index, distance, {}};
            continue;
        }
        XMMATRIX world = XMLoadFloat4x4(&inst.world), inverse = XMMatrixInverse(nullptr, world);
        XMVECTOR localOrigin = XMVector3TransformCoord(rayOrigin, inverse),
                 localDir = XMVector3Normalize(XMVector3TransformNormal(rayDir, inverse));
        auto& positions = inst.model->positions;
        auto& indices = inst.model->indices;
        float best = 1e30f;
        size_t bestTriangle = 0;
        for (size_t triangle = 0; triangle + 2 < indices.size(); triangle += 3) {
            float triangleDist;
            if (ray_tri(localOrigin, localDir, XMLoadFloat3(&positions[indices[triangle]]),
                        XMLoadFloat3(&positions[indices[triangle + 1]]),
                        XMLoadFloat3(&positions[indices[triangle + 2]]), triangleDist) &&
                triangleDist < best) {
                best = triangleDist;
                bestTriangle = triangle;
            }
        }
        if (best < 1e30f) {
            XMVECTOR worldPoint = XMVector3TransformCoord(localOrigin + localDir * best, world);
            float worldDist = XMVectorGetX(XMVector3Length(worldPoint - rayOrigin));
            if (worldDist < hit.distance) {
                hit.inst = index;
                hit.distance = worldDist;
                XMStoreFloat3(&hit.point, worldPoint);
                XMVECTOR corner = XMLoadFloat3(&positions[indices[bestTriangle]]),
                         localNormal = XMVector3Cross(XMLoadFloat3(&positions[indices[bestTriangle + 1]]) - corner,
                                                      XMLoadFloat3(&positions[indices[bestTriangle + 2]]) - corner);
                XMVECTOR worldNormal =
                    XMVector3Normalize(XMVector3TransformNormal(localNormal, XMMatrixTranspose(inverse)));
                if (XMVectorGetX(XMVector3Dot(worldNormal, rayDir)) > 0)
                    worldNormal = -worldNormal;  // the side the ray came from
                XMStoreFloat3(&hit.normal, worldNormal);
            }
        }
    }
    if (hit.inst >= 0 && (editor.project.inst[hit.inst].list != L_VISUAL))
        XMStoreFloat3(&hit.point, rayOrigin + rayDir * hit.distance);
    return hit;
}
