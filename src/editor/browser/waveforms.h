// A sound's audio decoded a part per frame within the frame's budget into kWaveColumns columns of its lowest and
// highest sample, kept in memory and on disk (cache\waves, keyed by the audio file and its place in the archives).
#pragma once
#include "browser/asset_index.h"
#include "browser/lru.h"
#include "core/file_reader.h"
#include "core/file_writer.h"
#include "game/ogg_stream.h"

static const int kWaveColumns = 256;
static const size_t kWaveCapacity = 1024;

// Over all channels, -127..127.
struct WavePeak {
    int8_t low = 0, high = 0;
};

struct WaveBuild {
    uint64_t totalFrames = 0;
    uint64_t framesSeen = 0;
    std::vector<WavePeak> peaks;
};

struct WaveJob {
    std::string key;
    fs::path file;
    OggStream stream;
    WaveBuild build;
    double milliseconds = 0;
};

struct WaveStats {
    int decoded = 0, fromDisk = 0, none = 0;
    double decodeMs = 0, worstDecodeMs = 0, worstSliceMs = 0;
};

// wanted: key and audio file of the sounds asked for this frame; none: sounds without one (no audio, undecodable);
// notSaved: keys the disk cache (folder, empty: none) was found not to hold; reading: reads asked, file -> key.
struct WaveCache {
    LruCache<std::vector<WavePeak>> memory{kWaveCapacity};
    std::vector<std::pair<std::string, std::string>> wanted;
    int waiting = 0;
    std::unordered_set<std::string> none, notSaved;
    std::unique_ptr<WaveJob> job;
    fs::path folder;
    FileWriter writer;
    FileReader reader;
    std::unordered_map<std::string, std::string> reading;
    uint64_t frame = 1;
    WaveStats stats;
};

void wave_start(WaveBuild& build, uint64_t totalFrames);
void wave_add(WaveBuild& build, const short* samples, int frames, int channels);
std::vector<WavePeak> waveform_peaks(const short* samples, uint64_t frames, int channels);
std::vector<uint8_t> wave_encode(const std::vector<WavePeak>& peaks);
bool wave_decode(const std::vector<uint8_t>& bytes, std::vector<WavePeak>& peaks);
std::string wave_key(const Vfs& vfs, const std::string& audio);
const std::vector<WavePeak>* wave_find(WaveCache& waves, const Vfs& vfs, const Asset& sound);
void wave_work(WaveCache& waves, const Vfs& vfs, Deadline deadline);
void wave_clear(WaveCache& waves);
