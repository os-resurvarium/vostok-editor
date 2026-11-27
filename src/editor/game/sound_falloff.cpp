#include "game/sound_falloff.h"
#include "core/nodes.h"
#include "game/sounds.h"

static const float kFullGain = 0.999f;
static const float kSilentGain = 0.001f;
static const float kSquareRootOfTwo = 1.41421356f;

float falloff_gain(const SoundFalloff& falloff, float distance) {
    float metres = std::max(distance, 1.f);
    if (!falloff.preset)
        return metres <= 2 ? 1 : 2 / metres;
    return std::clamp(falloff.volume.at(metres, 0, 0, 1), 0.f, 1.f);
}
// 1 m is the nearest distance the game measures.
void falloff_range(SoundFalloff& falloff) {
    falloff.full = 2;
    falloff.silent = 0;
    if (!falloff.preset || falloff.volume.keys.empty())
        return;
    falloff.full = falloff_gain(falloff, 1) >= kFullGain ? 1.f : 0.f;
    for (const FxKey& key : falloff.volume.keys) {
        if (falloff.full == 0 || key.high < kFullGain)
            break;
        falloff.full = std::max(falloff.full, key.time);
    }
    if (falloff.volume.keys.back().high <= kSilentGain)
        falloff.silent = falloff.volume.timeMax;
}
// A constant-power law scaled so the centre plays both channels at full volume. Not confirmed against the game:
// its panning table was not read.
void pan_gains(float pan, float& left, float& right) {
    float angle = (std::clamp(pan, -1.f, 1.f) + 1) * XM_PIDIV4;
    left = std::clamp(kSquareRootOfTwo * cosf(angle), 0.f, 1.f);
    right = std::clamp(kSquareRootOfTwo * sinf(angle), 0.f, 1.f);
}
// yaw is the editor camera's turn: 0 looks along +z.
AuditionMix audition_mix(const SoundFalloff& falloff, XMFLOAT3 listener, float yaw, XMFLOAT3 source) {
    AuditionMix mix;
    XMVECTOR toSource = XMLoadFloat3(&source) - XMLoadFloat3(&listener);
    mix.distance = XMVectorGetX(XMVector3Length(toSource));
    mix.falloff = falloff_gain(falloff, mix.distance);
    mix.gain = mix.falloff * falloff.volumeK;
    XMVECTOR right = XMVectorSet(cosf(yaw), 0, -sinf(yaw), 0);
    if (falloff.pan3d && mix.distance > 1e-4f)
        mix.pan = XMVectorGetX(XMVector3Dot(XMVector3Normalize(toSource), right));
    pan_gains(mix.pan, mix.left, mix.right);
    return mix;
}

// The .raw_options next to the audio file the sound plays (a collection or composite: its first item's). The
// preset's "spl" curve only drives the game's ducking between sounds, so the one-sound preview leaves it out.
SoundFalloff read_falloff(const Vfs& vfs, const std::string& name) {
    SoundFalloff falloff;
    std::string audio = snd_ogg(vfs, name);
    size_t lastSlash = audio.rfind('/');
    size_t cut = audio.find('.', lastSlash == std::string::npos ? 0 : lastSlash + 1);
    std::vector<uint8_t> bytes;
    if (audio.empty() || !vfs.read(audio.substr(0, cut) + ".raw_options", bytes))
        return falloff;
    try {
        bc::Node root = bc::load(bytes);
        const bc::Node* options = root.child("options");
        falloff.volumeK = getf(options, "volume_k", 1);
        falloff.pan3d = getf(options, "pan_3d", 1) > 0;
        std::string preset = gets(options, "spl_preset");
        if (!preset.empty() && vfs.read("sounds/spl/" + preset + ".spl", bytes)) {
            falloff.volume = fx_read_curve(bc::load(bytes).child("volume"));
            falloff.preset = !falloff.volume.keys.empty();
        }
    } catch (...) {
    }
    falloff_range(falloff);
    return falloff;
}
