#pragma once
#include "browser/model_info.h"
#include "browser/model_preview.h"
#include "browser/orbit.h"

struct BrowserUi;

// framedWithHuman: framed with the scale figure; spinFrom: the render clock when the auto-rotation began.
struct ModelPane {
    Orbit orbit;
    PreviewOptions options;
    std::string framedFor;
    bool framedWithHuman = false;
    ULONGLONG spinFrom = 0;
    ModelInfo info;
};

bool orbit_mouse(Orbit& orbit, float side, const std::function<void()>& beforeTurn);
PreviewLight preview_pane_light(Editor& editor, Renderer& renderer, PreviewBackground background);
void model_activate(Editor& editor, Renderer& renderer, const Asset& asset);
void model_preview_pane(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side);
void model_details(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset);
void model_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset);
