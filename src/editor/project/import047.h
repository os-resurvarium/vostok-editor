#pragma once
#include "core/common.h"

struct Import047 {
    int index;
    std::string model;
    float pos[3];
    bool available, take;
};

void find_047(Editor& editor);
void import_047(Editor& editor, Renderer& renderer);
