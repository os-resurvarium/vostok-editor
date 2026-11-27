// Built without Vorbis (VOSTOK_VORBIS=OFF) the decoder opens nothing.
#pragma once
#include "core/common.h"

struct OggInfo {
    bool valid = false;
    int channels = 0, rate = 0;
    uint64_t frames = 0;

    double seconds() const {
        return rate > 0 ? (double)frames / rate : 0;
    }
};

OggInfo ogg_info(const std::vector<uint8_t>& head, const std::vector<uint8_t>& tail);
OggInfo read_ogg_info(const Vfs& vfs, const std::string& path);

// open() keeps the bytes while it decodes; decode() gives the next interleaved 16-bit sample frames.
class OggStream {
public:
    OggStream() = default;
    OggStream(const OggStream&) = delete;
    OggStream& operator=(const OggStream&) = delete;
    ~OggStream();
    bool open(std::vector<uint8_t> bytes);
    int decode(std::vector<short>& samples, int frames);
    int channels() const {
        return channels_;
    }
    int rate() const {
        return rate_;
    }
    uint64_t frames() const {
        return frames_;
    }

private:
    std::vector<uint8_t> bytes_;
    void* decoder_ = nullptr;
    int channels_ = 0, rate_ = 0;
    uint64_t frames_ = 0;
};
