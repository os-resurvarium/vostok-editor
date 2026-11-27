#include "browser/texture_view.h"

// kTiles: copies across a tiled picture; kCheckerCell: in picture pixels.
static const float kMinZoom = 0.25f;
static const float kMaxZoom = 64;
static const float kZoomStep = 1.25f;
static const float kTiles = 3;
static const float kCheckerCell = 8;

// The colour itself, or one channel as grey. A one-channel texture (luminance) keeps its value in red.
ChannelMatrix channel_matrix(TextureChannel channel, bool alphaChecker, bool luminance) {
    ChannelMatrix matrix;
    int source = channel == TC_RED ? 0 : channel == TC_GREEN ? 1 : channel == TC_BLUE ? 2 : 3;
    if (channel == TC_RGB && luminance)
        source = 0;
    if (channel == TC_RGB && !luminance) {
        for (int row = 0; row < 3; row++)
            matrix.rows[row][row] = 1;
        matrix.checker = alphaChecker;
        return matrix;
    }
    for (int row = 0; row < 3; row++)
        matrix.rows[row][source] = 1;
    return matrix;
}

// At zoom 1 the whole texture fits the picture (its longer side across), centred on the pan; tiled, the texture's
// own copy is in the middle.
TextureWindow texture_window(const TextureView& view, int textureWidth, int textureHeight) {
    float aspect = (float)std::max(textureWidth, 1) / (float)std::max(textureHeight, 1);
    TextureWindow window;
    window.width = (aspect >= 1 ? 1 : 1 / aspect) / view.zoom;
    window.height = (aspect >= 1 ? aspect : 1) / view.zoom;
    if (view.tiled) {
        window.width *= kTiles;
        window.height *= kTiles;
    }
    window.u = 0.5f + view.panX - window.width / 2;
    window.v = 0.5f + view.panY - window.height / 2;
    return window;
}

// About a point of the picture (pointX, pointY in 0..1): the texture under that point stays under it.
void texture_view_zoom(TextureView& view, float wheel, float pointX, float pointY, int textureWidth,
                       int textureHeight) {
    TextureWindow before = texture_window(view, textureWidth, textureHeight);
    float underU = before.u + pointX * before.width;
    float underV = before.v + pointY * before.height;
    view.zoom = std::clamp(view.zoom * powf(kZoomStep, wheel), kMinZoom, kMaxZoom);
    TextureWindow after = texture_window(view, textureWidth, textureHeight);
    view.panX = underU - pointX * after.width + after.width / 2 - 0.5f;
    view.panY = underV - pointY * after.height + after.height / 2 - 0.5f;
}

// Pixels over a picture of `side` pixels: the texture follows the mouse.
void texture_view_pan(TextureView& view, float pixelsX, float pixelsY, float side, int textureWidth,
                      int textureHeight) {
    TextureWindow window = texture_window(view, textureWidth, textureHeight);
    view.panX -= pixelsX / std::max(side, 1.f) * window.width;
    view.panY -= pixelsY / std::max(side, 1.f) * window.height;
}

// A full chain, down to 1 x 1.
int mip_levels(int width, int height) {
    int levels = 1;
    for (int side = std::max(width, height); side > 1; side /= 2)
        levels++;
    return levels;
}

// Must match the preview shader's checkerboard.
bool checker_light(float pictureX, float pictureY) {
    int column = (int)floorf(pictureX / kCheckerCell);
    int row = (int)floorf(pictureY / kCheckerCell);
    return ((column + row) & 1) == 0;
}
