// A muted player (headless checks) keeps the state and the gains but opens no audio device.
#pragma once
#include "core/common.h"

struct IXAudio2;
struct IXAudio2MasteringVoice;
struct IXAudio2SourceVoice;

// samples: interleaved 16-bit; they must live while the voice reads them.
struct SoundPlayer {
    bool muted = false;
    IXAudio2* engine = nullptr;
    IXAudio2MasteringVoice* output = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    std::vector<short> samples;
    int channels = 0, rate = 0;
    bool loop = false, playing = false;
    float volume = 1, left = 1, right = 1;
};

// XAudio2's output matrix: rows are outputs.
struct OutputMatrix {
    float gains[2 * 2] = {};
    int sourceChannels = 1;
};

OutputMatrix output_matrix(int channels, float left, float right);
bool player_play(SoundPlayer& player, std::vector<short> samples, int channels, int rate, bool loop);
void player_stop(SoundPlayer& player);
void player_mix(SoundPlayer& player, float volume, float left, float right);
double player_seconds(const SoundPlayer& player);
bool player_busy(const SoundPlayer& player);
