// Pure data and math, no device. The same seed and the same time steps always give the same particles.
#pragma once
#include "core/common.h"

// The game's particle random numbers: its curve evaluation and its emitters use this same generator.
struct FxRandom {
    uint32_t state = 1;

    uint32_t advance() {
        state = state * 0x8088405u + 1;
        return state;
    }
    // 0..1, made as the game makes it.
    float next() {
        return (float)(((uint64_t)advance() * 0xffffu) >> 32) / 65535.f;
    }
};

// high / low: the file key's position.y + / - delta; smooth: key_type other than 3 (Hermite between keys, else
// straight).
struct FxKey {
    float time = 0, high = 0, low = 0, slopeLeft = 0, slopeRight = 0;
    bool smooth = true;
};

struct FxCurve {
    std::vector<FxKey> keys;
    float timeMin = 0, timeMax = 0;

    int segment(float time) const;
    float at(float time, float weightFirst, float weightSecond, float fallback) const;
};

// FX_AGE reads the curves at the time given (the particle's age fraction or the emitter's time), FX_RANDOM at a
// random point.
enum FxInput {
    FX_AGE,
    FX_RANDOM
};

// lower is curve1, or curve0 again when the file has none.
struct FxValue {
    FxCurve upper, lower;
    FxInput input = FX_AGE;
    bool set = false;

    float get(float time, uint32_t seed, FxRandom& random, float fallback) const;
};

enum FxShape {
    FX_POINT,
    FX_SPHERE,
    FX_BLOB,
    FX_BOX,
    FX_DISC,
    FX_CYLINDER,
    FX_LINE,
    FX_BONES
};

// A rectangle is a box without height, a cone a cylinder. bones: bit n is the n-th bone of the stand-in figure in
// particles.cpp, bit 0 the head.
struct FxDomain {
    FxShape shape = FX_POINT;
    XMFLOAT3 offset{0, 0, 0}, scale{1, 1, 1};
    float inner = 0, outer = 0, height = 0, width = 0, depth = 0;
    uint32_t bones = 0;
};

// time: the particle's age fraction.
struct FxColourKey {
    float time;
    XMFLOAT4 colour;
};

// magnitude at the domain's centre, minMagnitude at its edge; smooth: Smooth Perlin (a sum of octaves), else
// Perlin (octaves divided by their frequency).
struct FxTurbulence {
    float magnitude = 0, minMagnitude = 0, attenuation = 0, frequency = 0;
    int octaves = 0;
    float ratio[3] = {0, 0, 0};
    bool smooth = false;
    FxDomain domain;
};

// A kill volume: particles inside its domain die (outside, when killInside is off).
struct FxKillVolume {
    FxDomain domain;
    bool killInside = true;
};

struct FxEmitter {
    std::string name, material;
    // Empty texture: none; maskChannel 1 green, 3 alpha; subU / subV: the sub-images across and down.
    std::string emissionTexture, maskTexture;
    bool additive = true;
    int maskChannel = 3;
    float gain = 1;
    int subU = 1, subV = 1;
    // The game's renderer skips trails.
    bool billboard = false, trail = false;
    // rate per second; delay and duration in seconds; bursts: (time, count).
    FxValue rate, life;
    float delay = 0, duration = 0;
    int maxParticles = 200;
    std::vector<XMFLOAT2> bursts;
    FxDomain domain, randomVelocityDomain;
    bool randomVelocity = false;
    float randomVelocityScale = 1;
    // Start values (by the emitter's time) and values over the particle's life; [2]: width and height, [3]: x, y, z.
    FxValue size[2], sizeOverLife[2], velocity[3], rotation, rotationRate, acceleration[3], velocityOverLife[3];
    bool square = true;
    // Two colour rows (each particle blends between them at random) and their brightness factor.
    std::vector<FxColourKey> colours[2];
    float colourScale = 1;
    float gravity = 0;
    std::vector<FxTurbulence> turbulence;
    std::vector<FxKillVolume> killVolumes;
};

// emitters: every enabled one, in the file's order; unplayed: what the player leaves out, with how often it is used.
struct Fx {
    std::vector<FxEmitter> emitters;
    bool found = false;
    std::map<std::string, int> unplayed;
};

// Position and velocity relative to the effect; age and life in seconds, rotations in radians; seed: the curves'
// random numbers per key.
struct FxParticle {
    XMFLOAT3 position{0, 0, 0}, startVelocity{0, 0, 0}, velocity{0, 0, 0};
    float age = 0, life = 1, colourBlend = 0;
    float startWidth = 0, startHeight = 0, width = 0, height = 0;
    float rotation = 0, rotationRate = 0, fallSpeed = 0;
    uint32_t seed = 0;
    int steps = 0;
};

// owed: the particles per emitter the rate owes; cycle: the burst cycle each emitter played last.
struct FxRun {
    const Fx* fx = nullptr;
    float time = 0;
    uint32_t seed = 1;
    FxRandom random;
    std::vector<std::vector<FxParticle>> particles;
    std::vector<float> owed;
    std::vector<int> cycle;
};

// Looks for the step with the most particles in the effect's first seconds.
struct FxPeakSearch {
    FxRun run, best;
    float bestTime = 0;
    int bestCount = -1;
    bool done = false;
};

// The time step the preview, the thumbnails and the tests play with, and how far a peak is looked for (s).
static const float kFxStep = 1.f / 60;
static const float kFxPeakSeconds = 3;

FxValue fx_read_value(const bc::Node* property, const char* source = "source");
FxCurve fx_read_curve(const bc::Node* curveNode);
void fx_read(const bc::Node& root, Fx& fx);
void fx_read_material(const bc::Node& material, FxEmitter& emitter);
bool fx_load_file(const Vfs& vfs, const std::string& name, Fx& fx);
void fx_start(FxRun& run, const Fx* fx, uint32_t seed);
void fx_step(FxRun& run, float dt);
void fx_seek(FxRun& run, float time);
int fx_count(const FxRun& run);
bool fx_bounds(const FxRun& run, XMFLOAT3& low, XMFLOAT3& high);
float fx_length(const Fx& fx);
XMFLOAT4 fx_colour(const FxEmitter& emitter, float ageFraction, float blend);
void fx_peak_start(FxPeakSearch& search, const Fx* fx, uint32_t seed);
bool fx_peak_step(FxPeakSearch& search, int steps);
float fx_noise(float position, int seed);
float fx_octaves(float position, float frequency, int octaves, int seed, bool smooth);
