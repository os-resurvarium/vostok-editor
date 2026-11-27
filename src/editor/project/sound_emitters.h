#pragma once
#include "core/common.h"

enum SoundDrop {
    SOUND_DROP_NONE,
    SOUND_DROP_PLACED,
    SOUND_DROP_REPLACED
};

// Metres; the same lift as the Sounds window's "Add emitter at view centre".
static const float kEmitterLift = 1.5f;

int place_emitter(Editor& editor, Renderer& renderer, const std::string& sound, const float position[3],
                  const std::string& commandName);
void set_emitter_sound(Project& project, bc::Node& emitter, const std::string& sound, int resourceId);
SoundDrop drop_sound(Editor& editor, Renderer& renderer, const std::string& sound, FXMVECTOR rayOrigin,
                     FXMVECTOR rayDir);
