// The probe baker: light probes for imported geometry, captured in the editor.
#pragma once
#include "core/common.h"
#include "browser/asset_index.h"  // Deadline

struct ProbeBakeRun;

struct ProbeBake {
    // Kept until the size changes.
    ID3D11Texture2D *color = nullptr, *depth = nullptr, *stage = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    int size = 0;
    // Fitted on level_01's shipped probes (DC ~ 0.62 x sky and bounce + 0.12 x sun); without the sun, outdoor
    // probes came out 4x too dark.
    float sunShare = 0.12f;
    // waterTop: the highest water surface the last bake_floors call passed.
    bool hasTerrain = false;
    float waterTop = -1e30f;
    // bakelight ... 1: the level's own probes stay.
    bool keepLevelProbes = false;
    std::shared_ptr<ProbeBakeRun> run;
};

bool bake_add_sun(Editor& editor, Renderer& renderer, std::vector<float>& cube, int size, float ev, XMFLOAT3 at,
                  float share = 1);
bool bake_capture(Editor& editor, Renderer& renderer, UiState& ui, XMFLOAT3 at, int size, float ev,
                  std::vector<float>& cube);
void bake_sh(const std::vector<float>& cube, int size, float sh[9][3]);
std::string probe_bake(Editor& editor, Renderer& renderer, UiState& ui, float cell, int captureSize, float ev,
                       const float* areaMin, const float* areaMax, bool& ok);
std::string probe_bake_start(Editor& editor, Renderer& renderer, float cell, int captureSize, float ev,
                             const float* areaMin, const float* areaMax);
bool probe_bake_step(Editor& editor, Renderer& renderer, UiState& ui, Deadline deadline, std::string& report);
void probe_bake_cancel(Editor& editor, Renderer& renderer);
