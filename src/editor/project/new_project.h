#pragma once
#include "core/common.h"

void request_new_project(Editor& editor, UiState& ui);
void new_open(Editor& editor, Renderer& renderer, UiState& ui, const std::string& name);
std::string new_project(Editor& editor, Renderer& renderer, const std::string& base, const std::string& variant,
                        int keep, float plate, bool& ok);
void ui_new_project(Editor& editor, Renderer& renderer, UiState& ui, float windowWidth, float top);
