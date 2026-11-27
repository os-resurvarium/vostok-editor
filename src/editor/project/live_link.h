#pragma once
#include "core/common.h"

// Writes only into processes whose exe lies in the test copy folder. Field offsets: data/env_layout_069d.json;
// the struct is found in memory by matching the open map's own values.
struct LiveField {
    int offset;
    bool vec;
    bool u8 = false;
};

struct LiveLink {
    std::map<std::string, LiveField> layout;
    HANDLE process = nullptr;
    DWORD pid = 0;
    std::vector<uint64_t> envs;
    std::string status = "not attached";
    bool pushOnChange = true;
};

void live_attach(Settings& settings, Project& project, LiveLink& live);
void live_detach(LiveLink& live);
bool live_load_layout(const Settings& settings, LiveLink& live);
int live_push(Project& project, LiveLink& live, const bc::Node* only = nullptr);
