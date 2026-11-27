#include "browser/waveforms.h"

// A decode step checks the deadline. Raise the version to make every saved waveform stale.
static const int kDecodeStep = 4096;
static const char kWaveMagic[4] = {'V', 'W', 'A', 'V'};
static const uint16_t kWaveVersion = 1;

void wave_start(WaveBuild& build, uint64_t totalFrames) {
    build.totalFrames = std::max<uint64_t>(totalFrames, 1);
    build.framesSeen = 0;
    build.peaks.assign(kWaveColumns, WavePeak{});
}
// Interleaved frames; frames past the expected total go to the last column.
void wave_add(WaveBuild& build, const short* samples, int frames, int channels) {
    for (int frame = 0; frame < frames; frame++, build.framesSeen++) {
        uint64_t column = std::min<uint64_t>(build.framesSeen * kWaveColumns / build.totalFrames, kWaveColumns - 1);
        WavePeak& peak = build.peaks[column];
        for (int channel = 0; channel < channels; channel++) {
            int value = samples[(size_t)frame * channels + channel] / 258;  // -127..127
            peak.low = (int8_t)std::min<int>(peak.low, value);
            peak.high = (int8_t)std::max<int>(peak.high, value);
        }
    }
}
std::vector<WavePeak> waveform_peaks(const short* samples, uint64_t frames, int channels) {
    WaveBuild build;
    wave_start(build, frames);
    wave_add(build, samples, (int)frames, channels);
    return build.peaks;
}

// "VWAV", the version and the column count (16 bits each), then each column's lowest and highest value.
std::vector<uint8_t> wave_encode(const std::vector<WavePeak>& peaks) {
    std::vector<uint8_t> bytes(kWaveMagic, kWaveMagic + 4);
    uint16_t header[2] = {kWaveVersion, (uint16_t)peaks.size()};
    bytes.insert(bytes.end(), (const uint8_t*)header, (const uint8_t*)header + sizeof header);
    for (const WavePeak& peak : peaks) {
        bytes.push_back((uint8_t)peak.low);
        bytes.push_back((uint8_t)peak.high);
    }
    return bytes;
}
// False when it is not one of this version with kWaveColumns columns.
bool wave_decode(const std::vector<uint8_t>& bytes, std::vector<WavePeak>& peaks) {
    uint16_t header[2] = {0, 0};
    if (bytes.size() < 8 || memcmp(bytes.data(), kWaveMagic, 4))
        return false;
    memcpy(header, bytes.data() + 4, sizeof header);
    if (header[0] != kWaveVersion || header[1] != kWaveColumns || bytes.size() != 8 + 2u * kWaveColumns)
        return false;
    peaks.resize(kWaveColumns);
    for (int column = 0; column < kWaveColumns; column++)
        peaks[column] = {(int8_t)bytes[8 + 2 * column], (int8_t)bytes[9 + 2 * column]};
    return true;
}

// A file replaced in the overlay or moved by a game update gets a new waveform; empty when the file does not exist.
std::string wave_key(const Vfs& vfs, const std::string& audio) {
    uint64_t size = 0;
    if (audio.empty() || !vfs.size(audio, size))
        return "";
    auto entry = vfs.files.find(audio);
    uint64_t place = entry == vfs.files.end() ? 0 : ((uint64_t)entry->second.archive << 48) ^ entry->second.offset;
    return audio + "@" + std::to_string(size) + ":" + std::to_string(place);
}
// A hash of the key and the version, flat in the folder.
static fs::path saved_file(const WaveCache& waves, const std::string& key) {
    uint64_t hash = 14695981039346656037ull;
    for (char letter : key + "#" + std::to_string(kWaveVersion))
        hash = (hash ^ (uint8_t)letter) * 1099511628211ull;
    char name[32];
    snprintf(name, sizeof name, "%016llx.wave", (unsigned long long)hash);
    return waves.folder.empty() ? fs::path() : waves.folder / name;
}

// Null when not in memory, and the sound is queued for wave_work unless it has none.
const std::vector<WavePeak>* wave_find(WaveCache& waves, const Vfs& vfs, const Asset& sound) {
    if (!sound.metaKnown)
        return nullptr;
    std::string key = wave_key(vfs, sound.audio);
    if (key.empty())
        return nullptr;
    if (const std::vector<WavePeak>* found = waves.memory.find(key, waves.frame))
        return found;
    if (!waves.none.count(key))
        waves.wanted.push_back({key, sound.audio});
    return nullptr;
}

// What it evicts is simply dropped.
static void keep(WaveCache& waves, const std::string& key, std::vector<WavePeak> peaks) {
    std::vector<std::vector<WavePeak>> evicted;
    waves.memory.put(key, std::move(peaks), waves.frame, evicted);
}
// A readable one goes into memory, a missing one is decoded instead.
static void take_saved(WaveCache& waves) {
    for (FileRead& read : waves.reader.take()) {
        auto asked = waves.reading.find(read.path.u8string());
        if (asked == waves.reading.end())
            continue;  // asked for before wave_clear
        std::string key = std::move(asked->second);
        waves.reading.erase(asked);
        std::vector<WavePeak> peaks;
        if (!read.found || !wave_decode(read.bytes, peaks)) {
            waves.notSaved.insert(key);
            continue;
        }
        waves.stats.fromDisk++;
        keep(waves, key, std::move(peaks));
    }
}
// False (and the key has no waveform) when the file cannot be read or decoded.
static bool start_job(WaveCache& waves, const Vfs& vfs, const std::string& key, const std::string& audio) {
    auto started = std::chrono::steady_clock::now();
    auto job = std::make_unique<WaveJob>();
    std::vector<uint8_t> bytes;
    if (!vfs.read(audio, bytes) || !job->stream.open(std::move(bytes))) {
        waves.none.insert(key);
        waves.stats.none++;
        return false;
    }
    job->key = key;
    job->file = saved_file(waves, key);
    wave_start(job->build, job->stream.frames());
    job->milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    waves.job = std::move(job);
    return true;
}
// When the sound is through, keeps and saves its waveform and ends the job.
static void continue_job(WaveCache& waves, Deadline deadline) {
    WaveJob& job = *waves.job;
    auto started = std::chrono::steady_clock::now();
    std::vector<short> samples;
    bool finished = false;
    while (!finished && !past(deadline)) {
        int frames = job.stream.decode(samples, kDecodeStep);
        wave_add(job.build, samples.data(), frames, job.stream.channels());
        finished = frames == 0;
    }
    double slice = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    job.milliseconds += slice;
    waves.stats.worstSliceMs = std::max(waves.stats.worstSliceMs, slice);
    if (!finished)
        return;
    if (!job.file.empty()) {
        waves.writer.write(job.file, wave_encode(job.build.peaks));
        waves.notSaved.erase(job.key);
    }
    waves.stats.decoded++;
    waves.stats.decodeMs += job.milliseconds;
    waves.stats.worstDecodeMs = std::max(waves.stats.worstDecodeMs, job.milliseconds);
    keep(waves, job.key, std::move(job.build.peaks));
    waves.job.reset();
}

// First the cache files read meanwhile and the job in progress, then the others in the order asked (one new job at
// a time). What is left waits: its rows ask again while they are shown.
void wave_work(WaveCache& waves, const Vfs& vfs, Deadline deadline) {
    take_saved(waves);
    waves.waiting = 0;
    if (waves.job && !past(deadline))
        continue_job(waves, deadline);
    for (const auto& [key, audio] : waves.wanted) {
        if (waves.memory.find(key, waves.frame) || waves.none.count(key) || (waves.job && waves.job->key == key))
            continue;  // made meanwhile, has none, or in progress
        fs::path file = saved_file(waves, key);
        bool savedMaybe = !file.empty() && !waves.notSaved.count(key);
        if (savedMaybe) {
            if (waves.reading.emplace(file.u8string(), key).second)
                waves.reader.read(file);
            waves.waiting++;
        } else if (waves.job || past(deadline))
            waves.waiting++;
        else if (start_job(waves, vfs, key, audio))
            continue_job(waves, deadline);
    }
    waves.waiting += waves.job != nullptr;
    waves.wanted.clear();
    waves.frame++;
}

// The disk cache stays.
void wave_clear(WaveCache& waves) {
    waves.memory.clear();
    waves.job.reset();
    waves.reader.cancel();
    waves.reading.clear();
    waves.none.clear();
    waves.notSaved.clear();
    waves.wanted.clear();
    waves.waiting = 0;
    waves.stats = WaveStats{};
}
