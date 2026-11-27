// The measure tool: editor-only, its points live in the UI state and never go into the map.
#pragma once
#include "core/common.h"

// First to last point; horizontal: seen from above; height: last minus first, up positive; path: through all.
struct Measurement {
    float distance = 0, horizontal = 0, height = 0, path = 0;
};

struct MeasureTool {
    std::vector<XMFLOAT3> points;
    XMFLOAT3 hover{};
    bool hovering = false;
};

Measurement measure_points(const std::vector<XMFLOAT3>& points);
std::string measurement_text(const Measurement& measurement, size_t points);
void measure_input(Editor& editor, Renderer& renderer, MeasureTool& tool);
void measure_draw(Renderer& renderer, const MeasureTool& tool, ImDrawList* drawList);
