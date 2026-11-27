// How the texture preview shows a texture. Pure math, no device: texture_preview draws with these numbers, the unit
// tests check them.
#pragma once
#include "core/common.h"

enum TextureChannel {
    TC_RGB,
    TC_RED,
    TC_GREEN,
    TC_BLUE,
    TC_ALPHA
};

// zoom 1: the texture fills the picture; pan: the centre's offset in texture widths / heights.
struct TextureView {
    float zoom = 1;
    float panX = 0, panY = 0;
    TextureChannel channel = TC_RGB;
    int mip = 0;
    bool tiled = false;
    bool alphaChecker = true;
};

// Each of the picture's red, green and blue is a weighted sum of the texel's four channels (rows); checker: mixed
// over the checkerboard by the texel's alpha.
struct ChannelMatrix {
    float rows[3][4] = {};
    bool checker = false;
};

// u, v: the texture coordinate at the picture's top left; width, height: how far they run (more than 1 when tiled
// or zoomed out).
struct TextureWindow {
    float u = 0, v = 0, width = 1, height = 1;
};

ChannelMatrix channel_matrix(TextureChannel channel, bool alphaChecker, bool luminance);
TextureWindow texture_window(const TextureView& view, int textureWidth, int textureHeight);
void texture_view_zoom(TextureView& view, float wheel, float pointX, float pointY, int textureWidth, int textureHeight);
void texture_view_pan(TextureView& view, float pixelsX, float pixelsY, float side, int textureWidth, int textureHeight);
int mip_levels(int width, int height);
bool checker_light(float pictureX, float pictureY);
