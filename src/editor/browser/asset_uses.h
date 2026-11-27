#pragma once
#include "browser/asset_index.h"
#include "project/selection.h"

struct MapUses {
    std::vector<Sel> objects;
    int terrain = 0;
};

std::vector<std::string> materials_naming(const AssetIndex& index, const std::string& texture);
std::vector<std::string> models_using(const AssetIndex& index, AssetKind kind, const std::string& name);
MapUses map_meshes_using(const Project& project, const std::vector<std::string>& models);
