// Vegetation import: plants from a JSON description placed into the map.
#pragma once
#include "core/common.h"

struct SceneOptions;

std::string vegetation_import(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                              const SceneOptions& sceneOpt, bool& ok);
