// Shipped values come from the archives' client_project, without the overlay's edits.
#pragma once
#include "core/common.h"
#include "project/project.h"

// name empty: not read yet. A Project, so its object lists read as in the open map.
struct ShippedMap {
    std::string name;
    bool found = false;
    Project map;
    std::unordered_map<std::string, Sel> byId;
};

std::string object_id(const bc::Node& object);
void index_shipped(ShippedMap& shipped);
void load_shipped_map(ShippedMap& shipped, const Vfs& vfs, const std::string& map);
const bc::Node* shipped_object(const ShippedMap& shipped, const Project& project, const Sel& object);
const bc::Node* shipped_field(const ShippedMap& shipped, const Project& project, const Sel& object,
                              const std::vector<std::string>& path);
int reset_to_shipped(Project& project, const ShippedMap& shipped, const std::vector<Sel>& objects,
                     const std::vector<std::string>& path);
