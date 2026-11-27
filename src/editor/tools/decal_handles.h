// Width and height handles of a selected decal: dragging one resizes about the centre, one undo step per drag.
#pragma once
#include "core/common.h"
#include "project/selection.h"

// hover / drag: -1 none, 0 / 1 the width's sides, 2 / 3 the height's.
struct DecalHandles {
    int hover = -1, drag = -1;
    Sel decal;
};

bool decal_handles_input(Editor& editor, Renderer& renderer, FXMVECTOR rayOrigin, FXMVECTOR rayDir,
                         ImDrawList* drawList);
void decal_box_lines(Editor& editor, Renderer& renderer, const Sel& decal, uint32_t color);
