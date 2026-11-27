// The model preview's camera: it circles a target point. Pure math, no device.
#pragma once
#include "core/common.h"

static const float kOrbitFov = 0.698132f;  // 40 degrees, as the thumbnails

// Angles in radians, pitch above the horizon; distance in metres; fit: the distance that shows the whole model.
struct Orbit {
    float yaw = 0.6f, pitch = 0.35f;
    float distance = 1, fit = 1;
    XMFLOAT3 target{0, 0, 0};
};

void orbit_frame(Orbit& orbit, XMFLOAT3 low, XMFLOAT3 high);
void orbit_turn(Orbit& orbit, float pixelsX, float pixelsY);
void orbit_zoom(Orbit& orbit, float wheel);
void orbit_pan(Orbit& orbit, float pixelsX, float pixelsY, float paneHeight);
XMFLOAT3 orbit_eye(const Orbit& orbit);
XMMATRIX orbit_view(const Orbit& orbit);
XMMATRIX orbit_view_projection(const Orbit& orbit);
