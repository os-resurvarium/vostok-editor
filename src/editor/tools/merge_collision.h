// Merged collision: the collision of many objects joined per map cell.
#pragma once
#include "core/common.h"

struct MergeMesh {
    std::vector<XMFLOAT3> vertices;
    std::vector<uint32_t> indices;
};

std::string merge_collision(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& prefix,
                            float cell, bool& ok);
std::string merge_placed_collision(Editor& editor, Renderer& renderer, const std::string& prefix, float cell, bool& ok);
MergeMesh merge_lean(const MergeMesh& mesh, bool tree);
