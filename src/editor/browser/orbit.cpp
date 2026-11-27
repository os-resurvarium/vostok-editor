#include "browser/orbit.h"

// The zoom range is in factors of the fitting distance.
static const float kTurnPerPixel = 0.01f;
static const float kMaxPitch = 1.5f;
static const float kNearestZoom = 0.05f, kFarthestZoom = 8.f;

// From the distance that shows all of the box (its bounding sphere fills the view).
void orbit_frame(Orbit& orbit, XMFLOAT3 low, XMFLOAT3 high) {
    orbit.target = {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    float radius =
        std::max(0.05f, 0.5f * sqrtf((high.x - low.x) * (high.x - low.x) + (high.y - low.y) * (high.y - low.y) +
                                     (high.z - low.z) * (high.z - low.z)));
    orbit.fit = radius / sinf(kOrbitFov / 2) * 1.05f;
    orbit.distance = orbit.fit;
}
// Pixels dragged: right turns it about the up axis, down raises it.
void orbit_turn(Orbit& orbit, float pixelsX, float pixelsY) {
    orbit.yaw -= pixelsX * kTurnPerPixel;
    orbit.pitch = std::clamp(orbit.pitch + pixelsY * kTurnPerPixel, -kMaxPitch, kMaxPitch);
}
// Wheel notches up: closer.
void orbit_zoom(Orbit& orbit, float wheel) {
    orbit.distance =
        std::clamp(orbit.distance * powf(0.85f, wheel), orbit.fit * kNearestZoom, orbit.fit * kFarthestZoom);
}
// The point under the mouse follows the drag.
void orbit_pan(Orbit& orbit, float pixelsX, float pixelsY, float paneHeight) {
    float metresPerPixel = 2 * orbit.distance * tanf(kOrbitFov / 2) / std::max(paneHeight, 1.f);
    XMFLOAT3 eye = orbit_eye(orbit);
    XMVECTOR toEye = XMVector3Normalize(XMLoadFloat3(&eye) - XMLoadFloat3(&orbit.target));
    XMVECTOR left = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), toEye));  // the camera's left
    XMVECTOR up = XMVector3Cross(toEye, left);
    XMVECTOR moved = XMLoadFloat3(&orbit.target) + (left * pixelsX + up * pixelsY) * metresPerPixel;
    XMStoreFloat3(&orbit.target, moved);
}
XMFLOAT3 orbit_eye(const Orbit& orbit) {
    float flat = cosf(orbit.pitch) * orbit.distance;
    return {orbit.target.x + sinf(orbit.yaw) * flat, orbit.target.y + sinf(orbit.pitch) * orbit.distance,
            orbit.target.z - cosf(orbit.yaw) * flat};
}
XMMATRIX orbit_view(const Orbit& orbit) {
    XMFLOAT3 eye = orbit_eye(orbit);
    return XMMatrixLookAtLH(XMLoadFloat3(&eye), XMLoadFloat3(&orbit.target), XMVectorSet(0, 1, 0, 0));
}
// For a square picture; the near and far planes follow the distance.
XMMATRIX orbit_view_projection(const Orbit& orbit) {
    XMMATRIX view = orbit_view(orbit);
    float nearPlane = orbit.distance * 0.02f;
    float farPlane = orbit.distance + orbit.fit * 3;
    return view * XMMatrixPerspectiveFovLH(kOrbitFov, 1, nearPlane, farPlane);
}
