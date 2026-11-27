#pragma once
#include "core/common.h"
#include "project/selection.h"

// Metres. The box reaches from the decal's position along the projection axis; half of it sits in front of the surface.
static const float kNewDecalSize = 2.f;
static const float kNewDecalDepth = 1.f;

int place_decal(Editor& editor, Renderer& renderer, const std::string& material, XMFLOAT3 point, XMFLOAT3 normal,
                float yaw, const std::string& commandName);
int drop_decal(Editor& editor, Renderer& renderer, const std::string& material, FXMVECTOR rayOrigin, FXMVECTOR rayDir);
int place_decal_at_view_centre(Editor& editor, Renderer& renderer, const std::string& material);
int set_decal_material(Editor& editor, Renderer& renderer, const std::vector<Sel>& decals, const std::string& material);
void set_decal_size(Project& project, bc::Node& decal, const char* field, float size);
std::vector<Sel> selected_decals(Editor& editor);
std::string last_decal_material(Editor& editor);
