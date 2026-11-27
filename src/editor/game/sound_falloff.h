// The 0.69 client's 3D sound falloff, from the sound's .raw_options and its sounds/spl/<preset>.spl curves.
#pragma once
#include "core/common.h"
#include "game/particles.h"

// full: the distance (m) up to which it plays at full volume (0: not even at 1 m); silent: from which it is
// silent (0: never, the inverse-distance law without a preset).
struct SoundFalloff {
    bool preset = false;
    FxCurve volume;
    float volumeK = 1;
    bool pan3d = true;
    float full = 2, silent = 0;
};

// falloff: the gain of the distance alone; gain: with the volume factor; pan: -1 left .. 1 right.
struct AuditionMix {
    float distance = 0, falloff = 1, gain = 1, pan = 0, left = 1, right = 1;
};

float falloff_gain(const SoundFalloff& falloff, float distance);
void falloff_range(SoundFalloff& falloff);
AuditionMix audition_mix(const SoundFalloff& falloff, XMFLOAT3 listener, float yaw, XMFLOAT3 source);
void pan_gains(float pan, float& left, float& right);
SoundFalloff read_falloff(const Vfs& vfs, const std::string& name);
