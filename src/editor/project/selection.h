#pragma once
#include "core/common.h"

struct Sel {
    int list = -1, index = -1;
    bool valid() const {
        return list >= 0;
    }
    bool operator==(const Sel& other) const {
        return list == other.list && index == other.index;
    }
};

bool is_selected(Editor& editor, int list, int index);
long long sel_key(int list, int index);
void sel_changed(Editor& editor);
void sync_sel(Editor& editor);
