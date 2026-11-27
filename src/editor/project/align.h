#pragma once
#include "core/common.h"

enum AlignSide {
    ALIGN_MIN,
    ALIGN_CENTRE,
    ALIGN_MAX
};

struct AxisRange {
    float low = 0, high = 0;
};

std::vector<float> align_offsets(const std::vector<AxisRange>& ranges, AlignSide side);
std::vector<float> distribute_offsets(const std::vector<AxisRange>& ranges);
bool align_selection(Editor& editor, Renderer& renderer, int axis, AlignSide side);
bool distribute_selection(Editor& editor, Renderer& renderer, int axis);
