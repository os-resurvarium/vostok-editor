#include "tools/viewport.h"
#include "app/editor.h"
#include "project/project.h"
#include "project/selection.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/terrain_sculpt.h"

// Other sides and steeper angles are tried when a mesh is in the way.
void frame_selection(Editor& editor, Renderer& renderer) {
    Inst* instance = editor.sel.valid() ? inst_of(editor.project, editor.sel.list, editor.sel.index) : nullptr;
    if (!instance)
        return;
    XMVECTOR boxMin = XMLoadFloat3(&instance->wmin), boxMax = XMLoadFloat3(&instance->wmax),
             center = (boxMin + boxMax) * 0.5f;
    float radius = std::max(instance->list == L_VISUAL ? 1.5f : 3.f,
                            XMVectorGetX(XMVector3Length(boxMax - boxMin)) * 0.5f);  // markers: some context around
    float dist = std::max(4.f, radius / tanf(XMConvertToRadians(30)) * 1.15f);       // 60 deg vertical fov
    XMFLOAT3 toCenter;
    XMStoreFloat3(&toCenter, center - XMLoadFloat3(&renderer.cam.pos));
    float startYaw =
        (fabsf(toCenter.x) + fabsf(toCenter.z) > 1e-3f) ? atan2f(toCenter.x, toCenter.z) : renderer.cam.yaw;
    auto dir = [](float yaw, float pitch) {
        return XMVectorSet(cosf(pitch) * sinf(yaw), sinf(pitch), cosf(pitch) * cosf(yaw), 0);
    };
    float bestYaw = startYaw, bestPitch = -1.1f;
    bool found = false;
    for (float pitch : {-0.35f, -0.7f, -1.1f}) {
        for (float yawOffset : {0.f, 45.f, -45.f, 90.f, -90.f, 135.f, -135.f, 180.f}) {
            float yaw = startYaw + XMConvertToRadians(yawOffset);
            Hit hit = pick(editor, center, -dir(yaw, pitch), editor.sel.list, editor.sel.index, true);
            if (hit.inst < 0 || hit.distance > dist) {
                bestYaw = yaw;
                bestPitch = pitch;
                found = true;
                break;
            }
        }
        if (found)
            break;
    }
    XMStoreFloat3(&renderer.cam.pos, center - dir(bestYaw, bestPitch) * dist);
    renderer.cam.yaw = bestYaw;
    renderer.cam.pitch = bestPitch;
}

void viewport_input(Editor& editor, Renderer& renderer, float dt) {
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantCaptureMouse) {
        if (io.MouseWheel != 0 && !io.KeyCtrl)
            renderer.cam.speed = std::clamp(renderer.cam.speed * (io.MouseWheel > 0 ? 1.25f : 0.8f), 1.f, 500.f);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            renderer.cam.yaw += io.MouseDelta.x * 0.004f;
            renderer.cam.pitch = std::clamp(renderer.cam.pitch - io.MouseDelta.y * 0.004f, -1.55f, 1.55f);
        }
    }
    if (!io.WantCaptureKeyboard || ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        if (!io.KeyCtrl) {
            XMVECTOR fwd = XMVectorSet(cosf(renderer.cam.pitch) * sinf(renderer.cam.yaw), sinf(renderer.cam.pitch),
                                       cosf(renderer.cam.pitch) * cosf(renderer.cam.yaw), 0);
            XMVECTOR right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), fwd));
            XMVECTOR move = XMVectorZero();
            if (ImGui::IsKeyDown(ImGuiKey_W))
                move += fwd;
            if (ImGui::IsKeyDown(ImGuiKey_S))
                move -= fwd;
            if (ImGui::IsKeyDown(ImGuiKey_D))
                move += right;
            if (ImGui::IsKeyDown(ImGuiKey_A))
                move -= right;
            if (ImGui::IsKeyDown(ImGuiKey_E))
                move += XMVectorSet(0, 1, 0, 0);
            if (ImGui::IsKeyDown(ImGuiKey_Q))
                move -= XMVectorSet(0, 1, 0, 0);
            float step = renderer.cam.speed * (io.KeyShift ? 4.f : 1.f) * dt;
            XMStoreFloat3(&renderer.cam.pos, XMLoadFloat3(&renderer.cam.pos) + move * step);
        }
    }
    if (!editor.project.loaded)
        return;
    XMVECTOR rayOrigin, rayDir;
    ray_from_mouse(renderer, io.MousePos.x, io.MousePos.y, rayOrigin, rayDir);
    sync_sel(editor);
    if (!terrain_input(editor, renderer, rayOrigin, rayDir))
        tools_input(editor, renderer, rayOrigin, rayDir);
}
