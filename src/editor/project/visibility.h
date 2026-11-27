// Hiding is a view state only: the bake and the game keep hidden objects.
#pragma once
#include "core/common.h"
#include "project/project.h"

struct Sel;

// Never saved. Isolation also shows objects added after it began (index at or past listSizes); it ends when a list
// gets shorter (the indices moved). allShown turns every filter off while a tool works on the map's data.
struct ViewFilters {
    bool isolating = false;
    std::set<long long> kept;
    int listSizes[L_COUNT] = {};
    bool allShown = false;
};

// Shows every object while it exists: the probe bake and the height capture must see the map as the game does.
struct AllObjectsShown {
    explicit AllObjectsShown(Editor& owner);
    ~AllObjectsShown();
    Editor& editor;
    bool before;
};

bool view_hides(const Editor& editor, const Inst& inst);
bool inst_shown(const Editor& editor, const Inst& inst);
bool inst_selectable(const Editor& editor, const Inst& inst);
void set_hidden(Editor& editor, Renderer& renderer, const std::vector<Sel>& objects, bool hidden);
void set_frozen(Editor& editor, const std::vector<Sel>& objects, bool frozen);
void toggle_isolation(Editor& editor, Renderer& renderer);
void check_isolation(Editor& editor);
