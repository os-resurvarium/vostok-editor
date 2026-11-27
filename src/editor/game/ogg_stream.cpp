#include "game/ogg_stream.h"
#ifdef WITH_VORBIS
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#endif

// A page is at most 65 307 bytes, most are a few kilobytes: read a little of the end first, then the most a page
// can take.
static const uint64_t kTailSmall = 8192;
static const uint64_t kTailLarge = 65536 + 512;

static uint64_t little(const std::vector<uint8_t>& bytes, size_t at, int size) {
    uint64_t value = 0;
    for (int part = size - 1; part >= 0; part--)
        value = value << 8 | (at + part < bytes.size() ? bytes[at + part] : 0);
    return value;
}

// The channels and rate from the first page's identification header, the length in sample frames from the last
// page's granule position.
OggInfo ogg_info(const std::vector<uint8_t>& head, const std::vector<uint8_t>& tail) {
    OggInfo info;
    if (head.size() < 28 || memcmp(head.data(), "OggS", 4))
        return info;
    size_t packet = 27 + head[26];  // the page header, then its segment table
    if (packet + 16 > head.size() || head[packet] != 1 || memcmp(head.data() + packet + 1, "vorbis", 6))
        return info;
    info.channels = head[packet + 11];
    info.rate = (int)little(head, packet + 12, 4);
    info.valid = info.channels > 0 && info.rate > 0;
    for (size_t at = tail.size() >= 14 ? tail.size() - 14 : 0; at-- > 0;)
        if (!memcmp(tail.data() + at, "OggS", 4) && tail[at + 4] == 0) {
            info.frames = little(tail, at + 6, 8);
            break;
        }
    return info;
}

OggInfo read_ogg_info(const Vfs& vfs, const std::string& path) {
    std::vector<uint8_t> head, tail;
    uint64_t size = 0;
    if (!vfs.size(path, size) || !vfs.read_range(path, 0, 64, head))
        return OggInfo{};
    OggInfo info;
    for (uint64_t tailSize : {kTailSmall, kTailLarge}) {
        vfs.read_range(path, size > tailSize ? size - tailSize : 0, tailSize, tail);
        info = ogg_info(head, tail);
        if (!info.valid || info.frames > 0 || tailSize >= size)
            break;
    }
    return info;
}

#ifdef WITH_VORBIS
OggStream::~OggStream() {
    if (decoder_)
        stb_vorbis_close((stb_vorbis*)decoder_);
}
bool OggStream::open(std::vector<uint8_t> bytes) {
    bytes_ = std::move(bytes);
    int error = 0;
    stb_vorbis* decoder = stb_vorbis_open_memory(bytes_.data(), (int)bytes_.size(), &error, nullptr);
    if (!decoder)
        return false;
    stb_vorbis_info info = stb_vorbis_get_info(decoder);
    decoder_ = decoder;
    channels_ = info.channels;
    rate_ = (int)info.sample_rate;
    frames_ = stb_vorbis_stream_length_in_samples(decoder);
    return channels_ > 0;
}
// Returns the frames decoded; 0 at the end.
int OggStream::decode(std::vector<short>& samples, int frames) {
    samples.resize((size_t)frames * std::max(channels_, 1));
    int got = decoder_ ? stb_vorbis_get_samples_short_interleaved((stb_vorbis*)decoder_, channels_, samples.data(),
                                                                  (int)samples.size())
                       : 0;
    samples.resize((size_t)got * std::max(channels_, 1));
    return got;
}
#else
OggStream::~OggStream() = default;
bool OggStream::open(std::vector<uint8_t> bytes) {
    bytes_ = std::move(bytes);
    return false;
}
int OggStream::decode(std::vector<short>& samples, int) {
    samples.clear();
    return 0;
}
#endif
