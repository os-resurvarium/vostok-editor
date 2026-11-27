#include "game/sound_player.h"
#include <xaudio2.h>
#pragma comment(lib, "xaudio2.lib")

// A mono sound goes to both outputs by its left and right gain, a stereo sound keeps its channels apart.
OutputMatrix output_matrix(int channels, float left, float right) {
    OutputMatrix matrix;
    matrix.sourceChannels = channels >= 2 ? 2 : 1;
    if (matrix.sourceChannels == 1) {
        matrix.gains[0] = left;
        matrix.gains[1] = right;
    } else {
        matrix.gains[0] = left;
        matrix.gains[3] = right;
    }
    return matrix;
}

static bool open_device(SoundPlayer& player) {
    if (player.engine)
        return true;
    if (player.muted)
        return false;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // already set up in another mode: XAudio2 works with that too
    if (FAILED(XAudio2Create(&player.engine, 0, XAUDIO2_DEFAULT_PROCESSOR)))
        return false;
    if (FAILED(player.engine->CreateMasteringVoice(&player.output, 2))) {
        player.engine->Release();
        player.engine = nullptr;
        return false;
    }
    return true;
}
static void apply_mix(SoundPlayer& player) {
    if (!player.voice)
        return;
    OutputMatrix matrix = output_matrix(player.channels, player.left, player.right);
    player.voice->SetVolume(player.volume);
    player.voice->SetOutputMatrix(nullptr, matrix.sourceChannels, 2, matrix.gains);
}

// False when it cannot play; the state is kept all the same, and a muted player counts as playing.
bool player_play(SoundPlayer& player, std::vector<short> samples, int channels, int rate, bool loop) {
    player_stop(player);
    if (channels < 1 || channels > 2 || rate <= 0 || samples.empty())
        return false;
    player.samples = std::move(samples);
    player.channels = channels;
    player.rate = rate;
    player.loop = loop;
    player.playing = true;
    if (!open_device(player))
        return player.muted;
    WAVEFORMATEX format{
        WAVE_FORMAT_PCM, (WORD)channels, (DWORD)rate, (DWORD)(rate * channels * 2), (WORD)(channels * 2), 16, 0};
    if (FAILED(player.engine->CreateSourceVoice(&player.voice, &format)))
        return false;
    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = (UINT32)(player.samples.size() * sizeof(short));
    buffer.pAudioData = (const BYTE*)player.samples.data();
    buffer.Flags = XAUDIO2_END_OF_STREAM;
    buffer.LoopCount = loop ? XAUDIO2_LOOP_INFINITE : 0;
    player.voice->SubmitSourceBuffer(&buffer);
    apply_mix(player);
    player.voice->Start();
    return true;
}
// The samples are kept until the next play.
void player_stop(SoundPlayer& player) {
    player.playing = false;
    if (!player.voice)
        return;
    player.voice->Stop();
    player.voice->DestroyVoice();  // waits until the audio thread lets go of it
    player.voice = nullptr;
}
void player_mix(SoundPlayer& player, float volume, float left, float right) {
    player.volume = volume;
    player.left = left;
    player.right = right;
    apply_mix(player);
}
// Looping: the position within the sound's length.
double player_seconds(const SoundPlayer& player) {
    if (!player.voice || player.rate <= 0)
        return 0;
    XAUDIO2_VOICE_STATE state;
    player.voice->GetState(&state);
    uint64_t frames = player.samples.size() / std::max(player.channels, 1);
    uint64_t played = player.loop && frames ? state.SamplesPlayed % frames : std::min(state.SamplesPlayed, frames);
    return (double)played / player.rate;
}
// A muted player plays until stopped.
bool player_busy(const SoundPlayer& player) {
    if (!player.playing)
        return false;
    if (!player.voice)
        return player.muted;
    XAUDIO2_VOICE_STATE state;
    player.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    return state.BuffersQueued > 0;
}
