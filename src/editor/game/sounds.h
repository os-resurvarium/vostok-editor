#pragma once
#include "core/common.h"
#include "game/sound_falloff.h"
#include "game/sound_player.h"

struct SndEntry {
    std::string name;
    int id;  // 256 single, 257 composite, 258 collection
};

// spatial: heard in 3D from the camera at `at` (the emitter it was started for, or where the view looked); falloff
// is read for the sound named falloffFor.
struct Audition {
    float volume = 1;
    bool loop = false;
    bool spatial = false;
    XMFLOAT3 at{0, 0, 0};
    SoundFalloff falloff;
    std::string falloffFor;
    AuditionMix mix;
};

// ranges caches snd_range(); pickFor: what a sound picked in the Sounds window is for (1 emitter, 2 environment
// ambient).
struct Sounds {
    std::vector<SndEntry> library;
    SoundPlayer player;
    std::string playing;
    Audition audition;
    std::unordered_map<std::string, float> ranges;
    bool showRanges = true;
    int pickFor = 0;
};

int clone_object(Editor& editor, Renderer& renderer, int list, int index, XMFLOAT3 at, float lift = 0);
int snd_id(const Vfs& vfs, const std::string& name);
void snd_library(const Vfs& vfs, Sounds& sounds);
std::string snd_ogg(const Vfs& vfs, const std::string& name, int depth = 0);
float snd_range(const Vfs& vfs, Sounds& sounds, const std::string& name);
void sound_lines(Editor& editor, Renderer& renderer, UiState& ui, FXMVECTOR cp);
bool ends_with(const std::string& text, const char* suffix);
int first_of_type(Project& project, const char* type);
void snd_assign(Project& project, Log& log, Sounds& sounds, bc::Node* target, const SndEntry& sound);
bool snd_play(Vfs& vfs, Log& log, Sounds& sounds, const std::string& name, bool loop = false);
void snd_audition_update(const Vfs& vfs, Sounds& sounds, XMFLOAT3 listener, float yaw);
void snd_stop(Sounds& sounds);
void ui_sounds(Editor& editor, Renderer& renderer, UiState& ui, float top);
XMFLOAT3 view_point(Editor& editor, Renderer& renderer);
