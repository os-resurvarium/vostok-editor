// The 3D view's camera: framing the selection, the fly controls, the tools' input.
#pragma once
#include "core/common.h"

// yaw and pitch in radians.
struct Camera {
    XMFLOAT3 pos{0, 50, -50};
    float yaw = 0, pitch = -0.6f, speed = 20;
};

void frame_selection(Editor& editor, Renderer& renderer);
void viewport_input(Editor& editor, Renderer& renderer, float dt);
