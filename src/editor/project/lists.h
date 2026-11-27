#pragma once
#include "core/common.h"

// Shipped folders are sorted by map, not by kind, so the shelf is inferred from the path.
struct ModelShelf {
    std::string group, kind;
};

ModelShelf model_shelf(const std::string& name);
void scan_lists(Editor& editor);
