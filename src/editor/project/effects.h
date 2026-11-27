#pragma once
#include "core/common.h"
#include "project/selection.h"

enum EffectDrop {
    DROP_NONE,
    DROP_PLACED,
    DROP_SPOT
};

int place_effect(Editor& editor, Renderer& renderer, const std::string& name, const float position[3],
                 const std::string& commandName);
EffectDrop drop_effect(Editor& editor, Renderer& renderer, const std::string& name, FXMVECTOR rayOrigin,
                       FXMVECTOR rayDir);
std::map<std::string, std::vector<std::string>> weapon_effects(const Vfs& vfs);
