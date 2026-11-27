// Grass layers: the map's grass replaced by layers described in a JSON file.
#pragma once
#include "core/common.h"

std::string grass_layers(const Settings& settings, Project& project, Vfs& vfs, Renderer& renderer,
                         const std::string& descriptionPath);
