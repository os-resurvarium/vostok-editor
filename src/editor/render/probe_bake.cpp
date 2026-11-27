// Probe baker: the game cannot capture its environment probes, so the editor bakes them for imported geometry.
// shortcut: probe boxes by a regular grid (no room detection), one capture point per box; a large open map gets more
// probes than an artist would place. Revisit with merging of neighbours whose light is alike.
#include "render/probe_bake.h"
#include "app/commands.h"
#include "app/editor.h"
#include "app/tasks.h"
#include "core/nodes.h"
#include "game/anomalies.h"
#include "game/model_write.h"
#include "project/editor_data.h"
#include "project/edits.h"
#include "project/lists.h"
#include "project/project.h"
#include "project/visibility.h"
#include "render/atmosphere.h"
#include "render/gameview.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "tools/viewport.h"

struct BakeProbe {
    XMFLOAT3 capture, centre, halfSize;
    int size = 64;
    std::vector<float> cube;
    float sh[9][3];
    float border = 0.5f;
};  // border: probe_side_width, the fade into the neighbours (m)
static const float kBakeOpenCell = 64;  // one probe for a whole open cell (ground and sky only)
static const float kBakeFov = 92;       // a little over 90: the six views overlap at their edges
static const char* kBakePrefix = "environment_and_lights/probes/baked/";

// Kept until the size changes; false on failure.
static bool bake_targets(Renderer& renderer, int size) {
    if (renderer.probeBake.size == size && renderer.probeBake.color)
        return true;
    for (auto handle : {(IUnknown**)&renderer.probeBake.rtv, (IUnknown**)&renderer.probeBake.dsv,
                        (IUnknown**)&renderer.probeBake.color, (IUnknown**)&renderer.probeBake.depth,
                        (IUnknown**)&renderer.probeBake.stage})
        if (*handle) {
            (*handle)->Release();
            *handle = nullptr;
        }
    D3D11_TEXTURE2D_DESC colour{(UINT)size,
                                (UINT)size,
                                1,
                                1,
                                DXGI_FORMAT_R16G16B16A16_FLOAT,
                                {1, 0},
                                D3D11_USAGE_DEFAULT,
                                D3D11_BIND_RENDER_TARGET,
                                0,
                                0};
    D3D11_TEXTURE2D_DESC depth{
        (UINT)size, (UINT)size, 1, 1, DXGI_FORMAT_D32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL,
        0,          0};
    D3D11_TEXTURE2D_DESC stage = colour;
    stage.Usage = D3D11_USAGE_STAGING;
    stage.BindFlags = 0;
    stage.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(renderer.dev->CreateTexture2D(&colour, nullptr, &renderer.probeBake.color)) ||
        FAILED(renderer.dev->CreateRenderTargetView(renderer.probeBake.color, nullptr, &renderer.probeBake.rtv)) ||
        FAILED(renderer.dev->CreateTexture2D(&depth, nullptr, &renderer.probeBake.depth)) ||
        FAILED(renderer.dev->CreateDepthStencilView(renderer.probeBake.depth, nullptr, &renderer.probeBake.dsv)) ||
        FAILED(renderer.dev->CreateTexture2D(&stage, nullptr, &renderer.probeBake.stage)))
        return false;
    renderer.probeBake.size = size;
    return true;
}

// Capture view 0..5 looks along +x -x +y -y +z -z, as the cube's faces.
static XMVECTOR bake_forward(int view) {
    const float up = XMConvertToRadians(89.9f);
    const float yaw[6] = {XM_PIDIV2, -XM_PIDIV2, 0, 0, 0, XM_PI}, pitch[6] = {0, 0, up, -up, 0, 0};
    return XMVectorSet(cosf(pitch[view]) * sinf(yaw[view]), sinf(pitch[view]), cosf(pitch[view]) * cosf(yaw[view]), 0);
}

// Captures the cube (6 faces x size x size x rgb, D3D order and directions) of the light arriving at a point, in
// stored units; false if the graphics card fails.
bool bake_capture(Editor& editor, Renderer& renderer, UiState& ui, XMFLOAT3 at, int size, float ev,
                  std::vector<float>& cube) {
    if (!bake_targets(renderer, size))
        return false;
    AllObjectsShown allShown(editor);  // hidden objects light the map in the game too

    // Render the six views with the editor's game view, then put the camera and view settings back.
    std::vector<float> views((size_t)6 * size * size * 4);
    auto keepCam = renderer.cam;
    float keepFov = renderer.fovY, keepMul = renderer.gvExposureMul;
    bool keepGame = renderer.drawingGameView;
    for (int view = 0; view < 6; view++) {
        XMFLOAT3 forward;
        XMStoreFloat3(&forward, bake_forward(view));
        renderer.cam.pos = at;
        renderer.cam.pitch = asinf(std::clamp(forward.y, -1.f, 1.f));
        renderer.cam.yaw = atan2f(forward.x, forward.z);
        renderer.fovY = XMConvertToRadians(kBakeFov);
        renderer.drawingGameView = renderer.gameLighting = true;
        renderer.gvExposureMul = 1.f / (1.2f * exp2f(ev));
        render_scene(editor, renderer, ui, (UINT)size, (UINT)size, renderer.probeBake.rtv,
                     SceneDepth{nullptr, renderer.probeBake.dsv});
        renderer.ctx->CopyResource(renderer.probeBake.stage, renderer.probeBake.color);
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (FAILED(renderer.ctx->Map(renderer.probeBake.stage, 0, D3D11_MAP_READ, 0, &mapped))) {
            renderer.cam = keepCam;
            renderer.fovY = keepFov;
            renderer.gvExposureMul = keepMul;
            renderer.drawingGameView = renderer.gameLighting = keepGame;
            return false;
        }
        for (int row = 0; row < size; row++) {
            const uint16_t* source = (const uint16_t*)((const uint8_t*)mapped.pData + (size_t)row * mapped.RowPitch);
            for (int column = 0; column < size * 4; column++)
                views[((size_t)view * size * size + (size_t)row * size) * 4 + column] = half_to_float(source[column]);
        }
        renderer.ctx->Unmap(renderer.probeBake.stage, 0);
    }
    renderer.cam = keepCam;
    renderer.fovY = keepFov;
    renderer.gvExposureMul = keepMul;
    renderer.drawingGameView = renderer.gameLighting = keepGame;

    // Resample by direction into the D3D cube layout, picking the view that looks most that way.
    cube.assign((size_t)6 * size * size * 3, 0);
    float slope = tanf(XMConvertToRadians(kBakeFov) / 2);
    XMMATRIX view[6];
    for (int viewIndex = 0; viewIndex < 6; viewIndex++)
        view[viewIndex] = XMMatrixLookToLH(XMVectorZero(), bake_forward(viewIndex), XMVectorSet(0, 1, 0, 0));
    for (int face = 0; face < 6; face++)
        for (int row = 0; row < size; row++)
            for (int column = 0; column < size; column++) {
                // The texel's direction (faceU, faceV: -1..1 across the face).
                float faceU = 2 * (column + 0.5f) / size - 1, faceV = 2 * (row + 0.5f) / size - 1;
                const float directions[6][3] = {{1, -faceV, -faceU}, {-1, -faceV, faceU}, {faceU, 1, faceV},
                                                {faceU, -1, -faceV}, {faceU, -faceV, 1},  {-faceU, -faceV, -1}};
                XMVECTOR direction =
                    XMVector3Normalize(XMVectorSet(directions[face][0], directions[face][1], directions[face][2], 0));
                int best = 0;
                float bestDot = -2;
                for (int viewIndex = 0; viewIndex < 6; viewIndex++) {
                    float dot = XMVectorGetX(XMVector3Dot(direction, bake_forward(viewIndex)));
                    if (dot > bestDot) {
                        bestDot = dot;
                        best = viewIndex;
                    }
                }
                // Project the direction into that view and copy its pixel (negative and broken values become 0).
                XMFLOAT3 local;
                XMStoreFloat3(&local, XMVector3TransformNormal(direction, view[best]));
                float ndcX = local.x / (local.z * slope), ndcY = local.y / (local.z * slope);
                int pixelX = std::clamp((int)((ndcX + 1) / 2 * size), 0, size - 1),
                    pixelY = std::clamp((int)((1 - ndcY) / 2 * size), 0, size - 1);
                const float* source = &views[((size_t)best * size * size + (size_t)pixelY * size + pixelX) * 4];
                float* target = &cube[((size_t)face * size * size + (size_t)row * size + column) * 3];
                for (int channel = 0; channel < 3; channel++)
                    target[channel] = std::isfinite(source[channel]) ? std::max(source[channel], 0.f) : 0.f;
            }
    return true;
}

// Adds the sun as seen from the capture point (its 0.005 rad disk falls between the capture's pixels): its irradiance
// E = sun_intensity_r2 x sun_tint x transmittance x the solar constants (the game's sun shader colour x pi), spread
// over 3 x 3 texels around its direction so the encoding does not clip. Nothing (false) when the sun is off, below
// the horizon or hidden behind something.
bool bake_add_sun(Editor& editor, Renderer& renderer, std::vector<float>& cube, int size, float ev, XMFLOAT3 at,
                  float share) {
    AllObjectsShown allShown(editor);
    bc::Node* environment = env_node(editor.project);
    XMFLOAT3 toward = sun_dir(editor.project, renderer);
    if (getf(environment, "use_sun", 1) <= 0 || toward.y <= 0)
        return false;
    XMVECTOR direction = XMVector3Normalize(XMLoadFloat3(&toward));
    Hit blocked = pick(editor, XMVectorAdd(XMLoadFloat3(&at), XMVectorScale(direction, 0.3f)), direction, -1, -1, true);
    if (blocked.inst >= 0 && blocked.distance < 3000)
        return false;
    float tint[4] = {1, 1, 1, 1};
    getv(environment, "sun_tint", tint, 3);
    float transmittance[3] = {1, 1, 1};
    atm_sun_transmittance(editor.project, renderer, at.y, transmittance);
    const float solar[3] = {144809.859375f, 129443.617188f, 127098.890625f};
    float strength = share * getf(environment, "sun_intensity_r2", 1) / (1.2f * exp2f(ev));

    // Find the cube face and the face position (faceU, faceV: -1..1) the sun's direction points at.
    float dirX = toward.x, dirY = toward.y, dirZ = toward.z, absX = fabsf(dirX), absY = fabsf(dirY), absZ = fabsf(dirZ),
          faceU, faceV;
    int face;
    if (absX >= absY && absX >= absZ) {
        face = dirX > 0 ? 0 : 1;
        faceU = dirX > 0 ? -dirZ / absX : dirZ / absX;
        faceV = -dirY / absX;
    } else if (absY >= absZ) {
        face = dirY > 0 ? 2 : 3;
        faceU = dirX / absY;
        faceV = dirY > 0 ? dirZ / absY : -dirZ / absY;
    } else {
        face = dirZ > 0 ? 4 : 5;
        faceU = dirZ > 0 ? dirX / absZ : -dirX / absZ;
        faceV = -dirY / absZ;
    }

    // Spread the irradiance over the 3 x 3 texels as radiance (divided by their solid angle).
    int centreX = std::clamp((int)((faceU + 1) / 2 * size), 1, size - 2),
        centreY = std::clamp((int)((faceV + 1) / 2 * size), 1, size - 2);
    float texelAngle = 4.f / (size * size) / powf(1 + faceU * faceU + faceV * faceV, 1.5f);  // solid angle of a texel
    for (int channel = 0; channel < 3; channel++) {
        float irradiance = strength * tint[channel] * transmittance[channel] * solar[channel];
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                cube[((size_t)face * size * size + (size_t)(centreY + dy) * size + centreX + dx) * 3 + channel] +=
                    irradiance / (9 * texelAngle);
    }
    return true;
}

// Projects the cube onto SH9 the way the game's tools do: on a 16 px mip, then the band scales.
void bake_sh(const std::vector<float>& cube, int size, float sh[9][3]) {
    const int shSize = 16, step = size / shSize;
    const float basisFactor[9] = {0.282095f, 0.488603f, 0.488603f, 0.488603f, 1.092548f,
                                  1.092548f, 0.315392f, 1.092548f, 0.546274f};
    const float band[9] = {1.011f, 0.796f, 0.796f, 0.796f, 0.41f, 0.41f, 0.41f, 0.41f, 0.41f};
    double sum[9][3] = {}, weights = 0;
    for (int face = 0; face < 6; face++)
        for (int row = 0; row < shSize; row++)
            for (int column = 0; column < shSize; column++) {
                // The mean radiance of the step x step texels behind this 16 px texel.
                double radiance[3] = {0, 0, 0};
                for (int dy = 0; dy < step; dy++)
                    for (int dx = 0; dx < step; dx++)
                        for (int channel = 0; channel < 3; channel++)
                            radiance[channel] += cube[((size_t)face * size * size + (size_t)(row * step + dy) * size +
                                                       column * step + dx) *
                                                          3 +
                                                      channel];
                for (int channel = 0; channel < 3; channel++)
                    radiance[channel] /= step * step;

                // Its direction, the 9 SH basis values there, and its solid angle as the weight.
                float faceU = 2 * (column + 0.5f) / shSize - 1, faceV = 2 * (row + 0.5f) / shSize - 1;
                const float directions[6][3] = {{1, -faceV, -faceU}, {-1, -faceV, faceU}, {faceU, 1, faceV},
                                                {faceU, -1, -faceV}, {faceU, -faceV, 1},  {-faceU, -faceV, -1}};
                float length =
                    sqrtf(directions[face][0] * directions[face][0] + directions[face][1] * directions[face][1] +
                          directions[face][2] * directions[face][2]);
                float shX = -directions[face][0] / length, shY = -directions[face][1] / length,
                      shZ = directions[face][2] / length;  // axes (-x, -y, +z)
                float basis[9] = {basisFactor[0],
                                  basisFactor[1] * shY,
                                  basisFactor[2] * shZ,
                                  basisFactor[3] * shX,
                                  basisFactor[4] * shX * shY,
                                  basisFactor[5] * shY * shZ,
                                  basisFactor[6] * (3 * shZ * shZ - 1),
                                  basisFactor[7] * shX * shZ,
                                  basisFactor[8] * (shX * shX - shY * shY)};
                double weight = 1 / pow(1 + faceU * faceU + faceV * faceV, 1.5);
                for (int coefficient = 0; coefficient < 9; coefficient++)
                    for (int channel = 0; channel < 3; channel++)
                        sum[coefficient][channel] += radiance[channel] * basis[coefficient] * weight;
                weights += weight;
            }
    for (int coefficient = 0; coefficient < 9; coefficient++)
        for (int channel = 0; channel < 3; channel++)
            sh[coefficient][channel] = (float)(sum[coefficient][channel] * 4 * XM_PI / weights) * band[coefficient];
}

// Encodes the cube as a DXT5 cube .dds with mips down to 4 px, as the shipped probes are.
static std::vector<uint8_t> bake_dds(const std::vector<float>& cube, int size) {
    std::vector<uint8_t> body;
    int mips = 0;
    for (int face = 0; face < 6; face++) {
        std::vector<float> level(cube.begin() + (size_t)face * size * size * 3,
                                 cube.begin() + (size_t)(face + 1) * size * size * 3);
        int width = size;
        mips = 0;
        for (;;) {
            // Encode this mip block by block: colour = sqrt(radiance) / m, alpha = m / (1 + m).
            int blocks = std::max(1, width / 4);
            size_t at = body.size();
            body.resize(at + (size_t)blocks * blocks * 16);
            for (int blockY = 0; blockY < blocks; blockY++)
                for (int blockX = 0; blockX < blocks; blockX++) {
                    uint8_t px[16][4];
                    for (int pixel = 0; pixel < 16; pixel++) {
                        int pixelX = std::min(blockX * 4 + (pixel & 3), width - 1),
                            pixelY = std::min(blockY * 4 + (pixel >> 2), width - 1);
                        const float* radiance = &level[((size_t)pixelY * width + pixelX) * 3];
                        float root[3] = {sqrtf(radiance[0]), sqrtf(radiance[1]), sqrtf(radiance[2])},
                              scale = std::max({root[0], root[1], root[2], 1e-4f});
                        scale = std::min(scale, 254.f);
                        px[pixel][0] = (uint8_t)std::clamp(root[2] / scale * 255.f + 0.5f, 0.f, 255.f);
                        px[pixel][1] = (uint8_t)std::clamp(root[1] / scale * 255.f + 0.5f, 0.f, 255.f);
                        px[pixel][2] = (uint8_t)std::clamp(root[0] / scale * 255.f + 0.5f, 0.f, 255.f);
                        px[pixel][3] = (uint8_t)std::clamp(scale / (1 + scale) * 255.f + 0.5f, 0.f, 255.f);
                    }
                    uint8_t* out = &body[at + ((size_t)blockY * blocks + blockX) * 16];
                    bc3_alpha(px, out);
                    bc1_block(px, out + 8);
                }
            mips++;
            if (width <= 4)
                break;

            // The next mip: each texel the mean of 2 x 2.
            std::vector<float> half((size_t)(width / 2) * (width / 2) * 3);
            for (int row = 0; row < width / 2; row++)
                for (int column = 0; column < width / 2; column++)
                    for (int channel = 0; channel < 3; channel++)
                        half[((size_t)row * (width / 2) + column) * 3 + channel] =
                            (level[((size_t)(2 * row) * width + 2 * column) * 3 + channel] +
                             level[((size_t)(2 * row) * width + 2 * column + 1) * 3 + channel] +
                             level[((size_t)(2 * row + 1) * width + 2 * column) * 3 + channel] +
                             level[((size_t)(2 * row + 1) * width + 2 * column + 1) * 3 + channel]) /
                            4;
            level.swap(half);
            width /= 2;
        }
    }
    body.push_back(0);

    // The 128-byte DDS header: a DXT5 cube map with mips.
    std::vector<uint8_t> out(128, 0);
    uint32_t* header = (uint32_t*)out.data();
    memcpy(out.data(), "DDS ", 4);
    header[1] = 124;
    header[2] = 0xA100F;
    header[3] = (uint32_t)size;
    header[4] = (uint32_t)size;
    header[5] = (uint32_t)body.size();
    header[7] = (uint32_t)mips;
    header[19] = 32;
    header[20] = 4;
    memcpy(out.data() + 84, "DXT5", 4);
    header[27] = 0x401008;
    header[28] = 0xFE00;
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Every floor along a vertical (highest first): terrain, storeys, roofs; at most 6.
static std::vector<float> bake_floors(Editor& editor, Renderer& renderer, float worldX, float worldZ, float top) {
    std::vector<float> floors;
    float from = top;
    renderer.probeBake.waterTop = -1e30f;
    for (int hitIndex = 0; hitIndex < 6; hitIndex++) {
        Hit hit = ground_below(editor, worldX, worldZ, from);
        if (hit.inst < 0)
            break;
        const Inst& placed =
            editor.project.inst[hit.inst];  // far scenery (the base map's /background/ models) is no floor
        std::string model = gets(obj(editor.project, placed.list, placed.index), "model_name");
        // A new project's ground plate (import/<level>_<name>_terrain) is a placeholder once real terrain came in.
        bool plate = renderer.probeBake.hasTerrain && model.rfind("import/", 0) == 0 && model.size() > 8 &&
                     model.compare(model.size() - 8, 8, "_terrain") == 0 &&
                     model.find("/terrain_") == std::string::npos;
        auto is_water = [](const auto& surface) {
            return surface.mat && surface.mat->water;
        };
        bool water = placed.model && !placed.model->surfaces.empty() &&
                     std::all_of(placed.model->surfaces.begin(), placed.model->surfaces.end(), is_water);
        // Trees, rocks, props and vehicles are no floors either: only ground and buildings.
        std::string shelf = model_shelf(model).group;
        bool dressing = shelf == "Vegetation" || shelf == "Rocks, rubble, debris" || shelf == "Props" ||
                        shelf == "Vehicles" || model.find("/merged/") != std::string::npos;
        // A water surface is no floor: the bed below it is.
        bool scenery = model.find("/background/") != std::string::npos || plate || water || dressing;
        if (water)
            renderer.probeBake.waterTop = std::max(renderer.probeBake.waterTop, hit.point.y);
        if (hit.normal.y > 0.5f && !scenery)
            floors.push_back(hit.point.y);
        from = hit.point.y - 0.3f;
    }
    return floors;
}

// The shipped maps run with up to 161 probes; 182 crashed: the probe cubes' texture pool holds 144 + 32
// (texture_pool_config.cfg). 160 stays inside what shipped.
static const size_t kBakeMaxProbes = 160;

struct BakeArea {
    float low[3] = {1e30f, 1e30f, 1e30f};
    float high[3] = {-1e30f, -1e30f, -1e30f};
};

// The area: given, else every imported placement (model names under import/); empty (low above high) when neither.
static BakeArea bake_area(const Editor& editor, const float* areaMin, const float* areaMax) {
    BakeArea area;
    if (areaMin && areaMax) {
        memcpy(area.low, areaMin, sizeof area.low);
        memcpy(area.high, areaMax, sizeof area.high);
    } else
        for (auto& instance : editor.project.inst)
            if (instance.list == L_VISUAL && instance.model &&
                gets(obj(editor.project, L_VISUAL, instance.index), "model_name").rfind("import/", 0) == 0) {
                area.low[0] = std::min(area.low[0], instance.wmin.x);
                area.low[1] = std::min(area.low[1], instance.wmin.y);
                area.low[2] = std::min(area.low[2], instance.wmin.z);
                area.high[0] = std::max(area.high[0], instance.wmax.x);
                area.high[1] = std::max(area.high[1], instance.wmax.y);
                area.high[2] = std::max(area.high[2], instance.wmax.z);
            }
    return area;
}

static bool has_terrain(Editor& editor) {
    for (auto& instance : editor.project.inst)
        if (instance.list == L_VISUAL &&
            gets(obj(editor.project, L_VISUAL, instance.index), "model_name").find("/terrain_") != std::string::npos)
            return true;
    return false;
}

// The floors under a cell, sampled on a 4 x 4 grid: their range, and whether every sample has a single floor (open).
struct CellFloors {
    bool open = true;
    float lowest = 1e30f;
    float highest = -1e30f;
    int hits = 0;
};

static CellFloors cell_floors(Editor& editor, Renderer& renderer, float cellX, float cellZ, float openCell, float top) {
    CellFloors cellFloors;
    for (int sample = 0; sample < 16; sample++) {
        std::vector<float> floors = bake_floors(editor, renderer, cellX + openCell * ((sample % 4) + 0.5f) / 4,
                                                cellZ + openCell * ((sample / 4) + 0.5f) / 4, top);
        if (floors.empty())
            continue;
        cellFloors.hits++;
        cellFloors.open = cellFloors.open && floors.size() == 1;
        cellFloors.lowest = std::min(cellFloors.lowest, floors.back());
        cellFloors.highest = std::max(cellFloors.highest, floors.front());
    }
    return cellFloors;
}

// The cell's outdoor probe: one big probe from the ground to above the roofs.
static BakeProbe outdoor_probe(Editor& editor, Renderer& renderer, float cellX, float cellZ, float openCell,
                               const CellFloors& cellFloors, const BakeArea& area, int captureSize) {
    BakeProbe probe;
    probe.size = captureSize;
    float top = std::max(cellFloors.highest + 12, area.high[1] + 5);
    std::vector<float> middle =
        bake_floors(editor, renderer, cellX + openCell / 2, cellZ + openCell / 2, area.high[1] + 5);
    // Over a lake or river the floor is the bed: captured from there the probe sees the water from below
    // and the whole cell stays dark; stand on the water instead.
    float stand = std::max(middle.empty() ? (cellFloors.lowest + cellFloors.highest) / 2 : middle.front(),
                           renderer.probeBake.waterTop);
    // Captured from above the treetops: one point stands for the whole cell, and at eye height under a
    // tree the cell came out half as bright as its neighbours.
    probe.capture = {cellX + openCell / 2, stand + 22.f, cellZ + openCell / 2};
    probe.centre = {cellX + openCell / 2, (cellFloors.lowest - 1 + top) / 2, cellZ + openCell / 2};
    // Neighbours fade into each other over a fifth of the cell (the shipped maps: up to 26 m between
    // outdoor probes); with a 2 m border every cell's own light ended in a visible edge.
    probe.border = openCell * 0.2f;
    probe.halfSize = {openCell / 2 + probe.border / 2, (top - cellFloors.lowest + 1) / 2,
                      openCell / 2 + probe.border / 2};
    return probe;
}

// Built-up cell: a room probe for every space between two floors, per small cell.
static void room_probes(Editor& editor, Renderer& renderer, float cellX, float cellZ, float openCell, float cell,
                        const BakeArea& area, int captureSize, std::vector<BakeProbe>& rooms) {
    for (float roomX = cellX + cell / 2; roomX < cellX + openCell; roomX += cell)
        for (float roomZ = cellZ + cell / 2; roomZ < cellZ + openCell; roomZ += cell) {
            std::vector<float> floors = bake_floors(editor, renderer, roomX, roomZ, area.high[1] + 5);
            // Floor 0 is under the sky: the cell's own probe covers it.
            for (size_t floorIndex = 1; floorIndex < floors.size(); floorIndex++) {
                float ceiling = floors[floorIndex - 1];
                if (ceiling - floors[floorIndex] < 2.2f)
                    continue;  // a slab or a thin gap, not a space to stand in
                BakeProbe probe;
                probe.size = std::max(64, captureSize / 2);
                probe.capture = {roomX, floors[floorIndex] + 1.8f, roomZ};
                probe.centre = {roomX, (floors[floorIndex] + ceiling) / 2, roomZ};
                probe.halfSize = {cell / 2 + 1, (ceiling - floors[floorIndex]) / 2 + 0.5f, cell / 2 + 1};
                rooms.push_back(probe);
            }
        }
}

// Every cell gets one big outdoor probe (ground to above the roofs), so no part of the map is left without ambient
// light. Rooms (a floor with a floor above it) get their own probes from what the cap leaves, spread over the map.
static std::vector<BakeProbe> plan_probes(Editor& editor, Renderer& renderer, const BakeArea& area, float openCell,
                                          float cell, int captureSize) {
    std::vector<BakeProbe> probes;
    std::vector<BakeProbe> rooms;
    for (float cellX = area.low[0]; cellX < area.high[0] && probes.size() < kBakeMaxProbes; cellX += openCell)
        for (float cellZ = area.low[2]; cellZ < area.high[2] && probes.size() < kBakeMaxProbes; cellZ += openCell) {
            CellFloors cellFloors = cell_floors(editor, renderer, cellX, cellZ, openCell, area.high[1] + 5);
            if (!cellFloors.hits)
                continue;
            probes.push_back(outdoor_probe(editor, renderer, cellX, cellZ, openCell, cellFloors, area, captureSize));
            if (!cellFloors.open)
                room_probes(editor, renderer, cellX, cellZ, openCell, cell, area, captureSize, rooms);
        }
    // Take as many rooms as the cap leaves, evenly spread over the list.
    size_t spare = probes.size() < kBakeMaxProbes ? kBakeMaxProbes - probes.size() : 0;
    if (rooms.size() <= spare)
        probes.insert(probes.end(), rooms.begin(), rooms.end());
    else
        for (size_t room = 0; room < spare; room++)
            probes.push_back(rooms[room * rooms.size() / spare]);
    if (probes.size() > kBakeMaxProbes)
        probes.resize(kBakeMaxProbes);  // one dense built-up cell can overshoot the loop's check
    return probes;
}

// Removes the last bake's probes, and older probes inside the area unless kept; returns how many went.
static int remove_old_probes(const Renderer& renderer, bc::Node* clients, const BakeArea& area) {
    size_t before = clients->kids.size();
    auto old_probe = [&](const bc::Node& object) {
        if (gets(&object, "game_object_type") != "environment_probe")
            return false;
        if (gets(&object, "full_name").rfind(kBakePrefix, 0) == 0)
            return true;
        if (renderer.probeBake.keepLevelProbes)
            return false;
        float at[3] = {0, 0, 0};
        getv(&object, "position", at);
        return at[0] >= area.low[0] && at[0] <= area.high[0] && at[2] >= area.low[2] && at[2] <= area.high[2];
    };
    clients->kids.erase(std::remove_if(clients->kids.begin(), clients->kids.end(), old_probe), clients->kids.end());
    return (int)(before - clients->kids.size());
}

// What writing the baked probes needs: the probe list, a probe object to copy fields from, the texture options.
struct BakeOutput {
    bc::Node* clients;
    bc::Node probeTemplate;
    std::vector<uint8_t> options;
    std::string map;
    float ev;
};

// Writes the probes (textures into the overlay, objects into the map), replacing the previous pass's.
static void write_probes(Editor& editor, Renderer& renderer, const BakeOutput& output,
                         const std::vector<BakeProbe>& probes) {
    auto baked_probe = [](const bc::Node& object) {
        return gets(&object, "full_name").rfind(kBakePrefix, 0) == 0;
    };
    renderer.probeCubes.names.clear();  // the new cubes keep the old names: read them again
    bc::Node* clients = output.clients;
    clients->kids.erase(std::remove_if(clients->kids.begin(), clients->kids.end(), baked_probe), clients->kids.end());
    for (size_t index = 0; index < probes.size(); index++) {
        std::string texture = output.map + "/baked_" + std::to_string(index);
        overlay_write(editor.settings, "textures/environment_probes/" + texture + ".dds",
                      bake_dds(probes[index].cube, probes[index].size));
        overlay_write(editor.settings, "textures/environment_probes/" + texture + ".options", output.options);
        bc::Node probe = output.probeTemplate;
        fresh_guid(probe);
        strip_editor_fields(probe);
        if (bc::Node* field = probe.child("full_name"))
            field->set_text(kBakePrefix + std::to_string(index));
        if (bc::Node* field = probe.child("name"))
            field->set_text("baked_" + std::to_string(index));
        if (bc::Node* field = probe.child("texture"))
            field->set_text(texture);
        if (bc::Node* field = probe.child("capture_exposure_value"))
            field->val = (uint32_t)(int)output.ev;
        if (bc::Node* field = probe.child("geometry"))
            field->val = 1;
        if (bc::Node* field = probe.child("probe_side_width"))
            field->set_float(probes[index].border);
        float position[3] = {probes[index].centre.x, probes[index].centre.y, probes[index].centre.z},
              half[3] = {probes[index].halfSize.x, probes[index].halfSize.y, probes[index].halfSize.z},
              zero[3] = {0, 0, 0};
        setv(&probe, "position", position);
        setv(&probe, "scale", half);
        setv(&probe, "rotation", zero);
        for (int coefficient = 0; coefficient < 9; coefficient++)
            setv(&probe, ("sh_coefficient_" + std::to_string(coefficient)).c_str(), probes[index].sh[coefficient]);
        clients->kids.push_back(probe);
    }
    editor.project.dirty = true;
    rebuild(editor, renderer);
}

// A probe bake in progress, stepped by the frames: what it writes, its area and probes, its settings, how many probes
// it replaced, the pass (0 or 1) and the next probe to capture, when it began, and its task.
struct ProbeBakeRun {
    BakeOutput output;
    BakeArea area;
    std::vector<BakeProbe> probes;
    float openCell = 0, cell = 0, ev = 0;
    int captureSize = 0, replaced = 0, pass = 0;
    size_t next = 0;
    std::chrono::steady_clock::time_point started;
    int task = 0;
};

// The report: counts, area, mean ambient brightness (luminance of SH band 0) and time taken.
static std::string bake_report(const ProbeBakeRun& run, double seconds) {
    double mean = 0;
    for (auto& probe : run.probes)
        mean += (0.2126 * probe.sh[0][0] + 0.7152 * probe.sh[0][1] + 0.0722 * probe.sh[0][2]) * 0.282095;
    char head[300];
    int open = (int)std::count_if(run.probes.begin(), run.probes.end(),
                                  [&run](const BakeProbe& probe) { return probe.size == run.captureSize; });
    const BakeArea& area = run.area;
    snprintf(head, sizeof head,
             "lighting baked: %d probes (%d open %.0f m cells, %d in built-up %.0f m cells) over %.0f x %.0f m, %d "
             "earlier probes replaced, 2 passes, mean ambient %.3f (EV %.0f units), %.1f s\n",
             (int)run.probes.size(), open, run.openCell, (int)run.probes.size() - open, run.cell,
             area.high[0] - area.low[0], area.high[2] - area.low[2], run.replaced, mean / run.probes.size(), run.ev,
             seconds);
    return head;
}

// What a bake writes: the map's probe list, a probe to copy fields from, the game's probe texture options; "" when
// all are there, else why the bake cannot run.
static std::string bake_output(Editor& editor, float ev, BakeOutput& output) {
    output.clients = list_node(editor.project, L_CLIENT);
    output.ev = ev;
    if (!output.clients)
        return "the map has no client objects";
    const bc::Node* templateProbe = nullptr;
    for (auto& object : output.clients->kids)
        if (gets(&object, "game_object_type") == "environment_probe") {
            templateProbe = &object;
            break;
        }
    if (!templateProbe)
        return "the map has no environment probe to copy fields from (make it from a shipped map)";
    output.probeTemplate = *templateProbe;
    if (!editor.vfs.read("textures/environment_probes/level_01/day/global(1)_4869.options", output.options, false))
        return "the game's probe texture options are missing";
    output.map = editor.project.name.empty() ? "baked" : editor.project.name;
    for (auto& character : output.map)
        if (character == '\\')
            character = '/';
    return "";
}
// Plans a bake over the area (given, or else everything imported) and begins its command and task; "" when it
// started (the frames step it: probe_bake_step), else why it cannot run.
std::string probe_bake_start(Editor& editor, Renderer& renderer, float cell, int captureSize, float ev,
                             const float* areaMin, const float* areaMax) {
    if (!editor.project.loaded)
        return "open a map first";
    if (renderer.probeBake.run)
        return "a lighting bake is running";
    AllObjectsShown allShown(editor);  // the probes are planned around every object, hidden or not
    auto run = std::make_shared<ProbeBakeRun>();
    run->started = std::chrono::steady_clock::now();
    std::string problem = bake_output(editor, ev, run->output);
    if (!problem.empty())
        return problem;
    run->area = bake_area(editor, areaMin, areaMax);
    if (run->area.low[0] > run->area.high[0])
        return "nothing imported to bake for (or give an area)";
    renderer.probeBake.hasTerrain = has_terrain(editor);
    // Too many probes crash the game client at match start (kBakeMaxProbes).
    // shortcut: exact limit unknown, find it in the renderer.
    // Open cells are sized so the outdoor probes number about 100 (the shipped maps: one outdoor probe per 60-150 m;
    // a 2.5 km map gets 256 m cells); built-up places get the rest of kBakeMaxProbes.
    const BakeArea& area = run->area;
    run->openCell = std::max(kBakeOpenCell,
                             ceilf(sqrtf((area.high[0] - area.low[0]) * (area.high[2] - area.low[2]) / 100) / 32) * 32);
    run->cell = cell;
    run->ev = ev;
    run->captureSize = captureSize;
    run->probes = plan_probes(editor, renderer, area, run->openCell, cell, captureSize);
    if (run->probes.empty())
        return "no floor found in the area";
    // Remove the last bake, and older probes inside the area too: they were captured without the new geometry, and
    // the game averages overlapping probes (an old outdoor probe would light half of every new room).
    begin_command(editor.project, "Bake light probes");
    run->replaced = remove_old_probes(renderer, run->output.clients, area);
    run->task = task_begin(editor.tasks, "probes", "Bake lighting", "pass 1 of 2: sun and sky", true);
    renderer.probeBake.run = run;
    return "";
}
// Captures probes until the deadline; a pass's last probe writes them all (the second pass sees the first one's
// probes as ambient). True when the bake has ended: `report` then says how (a capture can fail on the graphics side).
bool probe_bake_step(Editor& editor, Renderer& renderer, UiState& ui, Deadline deadline, std::string& report) {
    ProbeBakeRun& run = *renderer.probeBake.run;
    AllObjectsShown allShown(editor);
    renderer.noAmbient = run.pass == 0;
    renderer.skyDiskScale = 0.001f;
    bool captured = true;
    while (run.next < run.probes.size() && captured && !past(deadline)) {
        BakeProbe& probe = run.probes[run.next];
        captured = bake_capture(editor, renderer, ui, probe.capture, probe.size, run.ev, probe.cube);
        if (captured) {
            bake_add_sun(editor, renderer, probe.cube, probe.size, run.ev, probe.capture, renderer.probeBake.sunShare);
            bake_sh(probe.cube, probe.size, probe.sh);
            run.next++;
        }
    }
    renderer.noAmbient = false;
    renderer.skyDiskScale = 1;
    task_step(editor.tasks, run.task, "probe " + std::to_string(run.next) + " of " + std::to_string(run.probes.size()),
              run.pass * (int64_t)run.probes.size() + (int64_t)run.next + 1, 2 * (int64_t)run.probes.size());
    if (!captured) {
        report = "capture failed (graphics)";
        task_end(editor.tasks, run.task, TaskState::Failed, report, "", "Try a smaller cube size");
        renderer.probeBake.run.reset();  // the command stays: Undo takes the partial bake back
        return true;
    }
    if (run.next < run.probes.size())
        return false;
    write_probes(editor, renderer, run.output, run.probes);
    if (run.pass == 0) {
        run.pass = 1;
        run.next = 0;
        task_stage(editor.tasks, run.task, "pass 2 of 2: with the first pass as bounce light");
        return false;
    }
    report = bake_report(run, std::chrono::duration<double>(std::chrono::steady_clock::now() - run.started).count());
    editor.log.status = report;
    task_end(editor.tasks, run.task, TaskState::Done);
    renderer.probeBake.run.reset();
    return true;
}
// Cancels the bake in progress: the map is as it was before it (its command undone and dropped).
void probe_bake_cancel(Editor& editor, Renderer& renderer) {
    if (!renderer.probeBake.run)
        return;
    task_end(editor.tasks, renderer.probeBake.run->task, TaskState::Cancelled);
    renderer.probeBake.run.reset();
    History& history = editor.project.history;
    undo(editor, renderer);
    history.commands.resize(history.done);  // no redo of a cancelled bake
    history.savedAt = std::min(history.savedAt, history.done);
}
// Bakes probes over the area (given, or else everything imported) at once and writes them into the map; returns a
// report (the --do bakelight command; the Import window steps a bake over frames instead).
std::string probe_bake(Editor& editor, Renderer& renderer, UiState& ui, float cell, int captureSize, float ev,
                       const float* areaMin, const float* areaMax, bool& ok) {
    std::string report = probe_bake_start(editor, renderer, cell, captureSize, ev, areaMin, areaMax);
    ok = report.empty();
    if (!ok)
        return report;
    while (!probe_bake_step(editor, renderer, ui, deadline_in(60000), report)) {
    }
    ok = report.rfind("lighting baked", 0) == 0;
    return report;
}
