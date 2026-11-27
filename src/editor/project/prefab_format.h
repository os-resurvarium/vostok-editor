#pragma once
#include "core/common.h"
#include "render/models.h"

static const int kPrefabFormat = 1;

// key stays stable across edits: linked copies find their objects by it. node's transform is relative to the pivot.
struct PrefabObject {
    std::string key;
    int list = 0;
    CollisionKinds collision;
    bc::Node node;
};

// revision counts saves: a linked copy placed from an older one is out of date. Name and catalog come from the path.
struct Prefab {
    int revision = 1;
    std::string author, description;
    std::vector<std::string> tags;
    std::vector<PrefabObject> objects;
};

std::string prefab_text(const Prefab& prefab);
bool parse_prefab(const std::string& text, Prefab& prefab, std::string& error);
const char* list_word(int list);
