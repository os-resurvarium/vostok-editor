#include "browser/material_preview.h"
#include "browser/search.h"
#include "browser/texture_view.h"
#include "browser/waveforms.h"
#include "core/common.h"
#include "game/ogg_stream.h"
#include "game/sound_falloff.h"
#include "game/sound_player.h"
#include "render/textures.h"
#include "test.h"

namespace {
// A straight curve key (no bend: both ends of a segment straight) at a distance with a gain.
FxKey straight_key(float time, float value) {
    FxKey key;
    key.time = time;
    key.high = key.low = value;
    key.smooth = false;
    return key;
}
SoundFalloff preset_falloff(std::vector<FxKey> keys) {
    SoundFalloff falloff;
    falloff.preset = true;
    falloff.volume.keys = std::move(keys);
    falloff.volume.timeMin = falloff.volume.keys.front().time;
    falloff.volume.timeMax = falloff.volume.keys.back().time;
    falloff_range(falloff);
    return falloff;
}
// A DDS header of a format, size and mip count (fourCC or, empty, an 8-bit luminance one); cube: six faces.
std::vector<uint8_t> dds_header(const char* fourCc, uint32_t width, uint32_t height, uint32_t mips, bool cube = false) {
    std::vector<uint8_t> bytes(128, 0);
    memcpy(bytes.data(), "DDS ", 4);
    uint32_t fields[3] = {height, width, mips};
    memcpy(bytes.data() + 12, fields, 8);
    memcpy(bytes.data() + 28, fields + 2, 4);
    if (fourCc[0])
        memcpy(bytes.data() + 84, fourCc, 4);
    else {
        uint32_t luminance[2] = {0x20000, 8};
        memcpy(bytes.data() + 80, luminance, 4);
        memcpy(bytes.data() + 88, luminance + 1, 4);
    }
    uint32_t caps2 = cube ? 0xFE00 : 0;
    memcpy(bytes.data() + 112, &caps2, 4);
    return bytes;
}
// The first page of an Ogg Vorbis stream: page header, one segment, the identification packet.
std::vector<uint8_t> ogg_head(int channels, uint32_t rate) {
    std::vector<uint8_t> bytes(27, 0);
    memcpy(bytes.data(), "OggS", 4);
    bytes[26] = 1;        // one segment
    bytes.push_back(30);  // of 30 bytes
    bytes.push_back(1);   // packet type: identification
    for (char letter : std::string("vorbis"))
        bytes.push_back((uint8_t)letter);
    bytes.insert(bytes.end(), 4, 0);  // the Vorbis version
    bytes.push_back((uint8_t)channels);
    for (int part = 0; part < 4; part++)
        bytes.push_back((uint8_t)(rate >> (8 * part)));
    bytes.resize(28 + 30, 0);
    return bytes;
}
// The end of an Ogg stream: some bytes, then a last page whose granule position is `frames`.
std::vector<uint8_t> ogg_tail(uint64_t frames) {
    std::vector<uint8_t> bytes(100, 0x55);
    std::vector<uint8_t> page(27, 0);
    memcpy(page.data(), "OggS", 4);
    page[5] = 4;  // the end of the stream
    for (int part = 0; part < 8; part++)
        page[6 + part] = (uint8_t)(frames >> (8 * part));
    bytes.insert(bytes.end(), page.begin(), page.end());
    bytes.insert(bytes.end(), 40, 0x33);
    return bytes;
}
Asset sound_asset(float seconds, int channels) {
    Asset asset;
    asset.kind = A_SOUND;
    asset.name = asset.lowerName = "ambient/test";
    asset.metaKnown = true;
    asset.seconds = seconds;
    asset.channels = channels;
    return asset;
}
}  // namespace

TEST(texture_channels_and_alpha_display) {
    ChannelMatrix colour = channel_matrix(TC_RGB, true, false);
    for (int row = 0; row < 3; row++)
        for (int column = 0; column < 4; column++)
            CHECK_EQ(colour.rows[row][column], row == column ? 1.f : 0.f);
    CHECK(colour.checker);  // the alpha as a checkerboard behind the colour
    CHECK(!channel_matrix(TC_RGB, false, false).checker);
    ChannelMatrix alpha = channel_matrix(TC_ALPHA, true, false);
    ChannelMatrix green = channel_matrix(TC_GREEN, true, false);
    for (int row = 0; row < 3; row++) {
        CHECK_EQ(alpha.rows[row][3], 1.f);  // every output channel shows the alpha: grey
        CHECK_EQ(alpha.rows[row][0], 0.f);
        CHECK_EQ(green.rows[row][1], 1.f);
    }
    CHECK(!alpha.checker);
    ChannelMatrix luminance = channel_matrix(TC_RGB, true, true);
    for (int row = 0; row < 3; row++)
        CHECK_EQ(luminance.rows[row][0], 1.f);  // a one-channel texture: its red as grey
    CHECK(!luminance.checker);
    CHECK(checker_light(0, 0));
    CHECK(!checker_light(8, 0));
    CHECK(!checker_light(0, 9));
    CHECK(checker_light(8, 8));
}

TEST(texture_window_fit_zoom_pan_and_tiles) {
    TextureView view;
    TextureWindow square = texture_window(view, 256, 256);
    CHECK_NEAR(square.u, 0, 1e-6);
    CHECK_NEAR(square.width, 1, 1e-6);
    TextureWindow wide = texture_window(view, 512, 256);  // the longer side fits: rows above and below it
    CHECK_NEAR(wide.width, 1, 1e-6);
    CHECK_NEAR(wide.height, 2, 1e-6);
    CHECK_NEAR(wide.v, -0.5, 1e-6);
    view.tiled = true;
    TextureWindow tiles = texture_window(view, 256, 256);
    CHECK_NEAR(tiles.u, -1, 1e-6);  // three copies across, the texture's own in the middle
    CHECK_NEAR(tiles.width, 3, 1e-6);
    view = TextureView{};
    texture_view_zoom(view, 1, 0.25f, 0.75f, 256, 256);
    TextureWindow zoomed = texture_window(view, 256, 256);
    CHECK_NEAR(zoomed.u + 0.25f * zoomed.width, 0.25, 1e-5);  // the texel under the point stays under it
    CHECK_NEAR(zoomed.v + 0.75f * zoomed.height, 0.75, 1e-5);
    CHECK_NEAR(view.zoom, 1.25, 1e-6);
    texture_view_zoom(view, 100, 0.5f, 0.5f, 256, 256);
    CHECK_NEAR(view.zoom, 64, 1e-4);
    view = TextureView{};
    texture_view_pan(view, 50, 0, 100, 256, 256);  // half the picture to the right: the texture follows
    CHECK_NEAR(texture_window(view, 256, 256).u, -0.5, 1e-6);
    CHECK_EQ(mip_levels(512, 512), 10);
    CHECK_EQ(mip_levels(4096, 1024), 13);
    CHECK_EQ(mip_levels(1, 1), 1);
}

TEST(dds_header_formats_levels_and_faces) {
    DdsInfo dxt1 = dds_info(dds_header("DXT1", 64, 32, 7));
    CHECK(dxt1.valid);
    CHECK_EQ(dxt1.formatName, std::string("DXT1"));
    uint32_t pitch = 0;
    CHECK_EQ(dds_level_bytes(dxt1, 0, &pitch), 16u * 8 * 8);  // 16 x 8 blocks of 8 bytes
    CHECK_EQ(pitch, 128u);
    CHECK_EQ(dds_level_bytes(dxt1, 6), 8u);  // 1 x 1: one block
    CHECK_EQ(dxt1.faceBytes, 1024u + 256 + 64 + 16 + 8 + 8 + 8);
    DdsInfo dxt5 = dds_info(dds_header("DXT5", 16, 16, 1, true));
    CHECK(dxt5.valid && dxt5.cube);
    CHECK_EQ(dxt5.faceBytes, 256u);
    DdsInfo luminance = dds_info(dds_header("", 8, 4, 1));
    CHECK(luminance.valid);
    CHECK_EQ(luminance.formatName, std::string("L8"));
    CHECK_EQ(luminance.faceBytes, 32u);
    CHECK(!dds_info(dds_header("ATI2", 16, 16, 1)).valid);
    CHECK(!dds_info(std::vector<uint8_t>(64, 0)).valid);
}

TEST(material_shapes_meshes) {
    MeshData sphere = shape_mesh(MS_SPHERE);
    CHECK_EQ(sphere.vertices.size(), 25u * 49);
    CHECK_EQ(sphere.indices.size(), 24u * 48 * 6);
    CHECK_EQ(sphere.indexSize, 4u);
    bool unit = true;
    for (const GpuVertex& vertex : sphere.vertices) {
        float length = sqrtf(vertex.normal[0] * vertex.normal[0] + vertex.normal[1] * vertex.normal[1] +
                             vertex.normal[2] * vertex.normal[2]);
        float radius = sqrtf(vertex.position[0] * vertex.position[0] + vertex.position[1] * vertex.position[1] +
                             vertex.position[2] * vertex.position[2]);
        unit &= fabsf(length - 1) < 1e-4f && fabsf(radius - 0.5f) < 1e-4f;
    }
    CHECK(unit);
    MeshData cube = shape_mesh(MS_CUBE);
    CHECK_EQ(cube.vertices.size(), 24u);
    CHECK_EQ(cube.indices.size(), 36u);
    MeshData plane = shape_mesh(MS_PLANE);
    CHECK_EQ(plane.vertices.size(), 4u);
    CHECK_EQ(plane.indices.size(), 6u);
    CHECK_EQ(plane.vertices[2].uv[0], 2.f);  // the texture repeated twice across
    for (uint32_t index : cube.indices)
        CHECK(index < cube.vertices.size());
}

TEST(sound_falloff_by_distance) {
    SoundFalloff none;  // no preset: full up to 2 m, then 2 / distance; the distance counts from 1 m
    CHECK_NEAR(falloff_gain(none, 0.2f), 1, 1e-6);
    CHECK_NEAR(falloff_gain(none, 2), 1, 1e-6);
    CHECK_NEAR(falloff_gain(none, 8), 0.25, 1e-6);
    SoundFalloff ramp = preset_falloff({straight_key(0, 1), straight_key(4, 1), straight_key(10, 0)});
    CHECK_NEAR(falloff_gain(ramp, 0.5f), 1, 1e-6);
    CHECK_NEAR(falloff_gain(ramp, 7), 0.5, 1e-5);
    CHECK_NEAR(falloff_gain(ramp, 12), 0, 1e-6);
    CHECK_NEAR(ramp.full, 4, 1e-6);
    CHECK_NEAR(ramp.silent, 10, 1e-6);
    SoundFalloff early = preset_falloff({straight_key(0, 1), straight_key(10, 0)});
    CHECK_NEAR(falloff_gain(early, 0.3f), 0.9, 1e-5);  // under 1 m: as at 1 m
    CHECK_EQ(early.full, 0.f);                         // not at full volume even at 1 m
    SoundFalloff endless = preset_falloff({straight_key(0, 1), straight_key(10, 0.5f)});
    CHECK_EQ(endless.silent, 0.f);
}

TEST(sound_pan_and_mix_from_the_camera) {
    float left = 0, right = 0;
    pan_gains(0, left, right);
    CHECK_NEAR(left, 1, 1e-6);
    CHECK_NEAR(right, 1, 1e-6);
    pan_gains(1, left, right);
    CHECK_NEAR(left, 0, 1e-6);
    CHECK_NEAR(right, 1, 1e-6);
    pan_gains(0.5f, left, right);
    CHECK_NEAR(left, 1.41421356 * cos(3 * 3.14159265 / 8), 1e-5);
    CHECK_NEAR(right, 1, 1e-6);
    SoundFalloff none;
    none.volumeK = 0.5f;
    AuditionMix ahead = audition_mix(none, {0, 0, 0}, 0, {0, 0, 4});  // the camera looks along +z
    CHECK_NEAR(ahead.distance, 4, 1e-5);
    CHECK_NEAR(ahead.falloff, 0.5, 1e-6);
    CHECK_NEAR(ahead.gain, 0.25, 1e-6);  // with the volume factor
    CHECK_NEAR(ahead.pan, 0, 1e-6);
    AuditionMix side = audition_mix(none, {0, 0, 0}, 0, {5, 0, 0});
    CHECK_NEAR(side.pan, 1, 1e-5);  // +x is the camera's right at yaw 0
    CHECK_NEAR(side.left, 0, 1e-5);
    AuditionMix turned = audition_mix(none, {0, 0, 0}, 3.14159265f / 2, {5, 0, 0});
    CHECK_NEAR(turned.pan, 0, 1e-5);  // turned to look along +x: ahead
    none.pan3d = false;
    CHECK_NEAR(audition_mix(none, {0, 0, 0}, 0, {5, 0, 0}).pan, 0, 1e-6);
}

TEST(sound_output_matrix) {
    OutputMatrix mono = output_matrix(1, 0.25f, 0.75f);
    CHECK_EQ(mono.sourceChannels, 1);
    CHECK_EQ(mono.gains[0], 0.25f);  // [channels * output + source]
    CHECK_EQ(mono.gains[1], 0.75f);
    OutputMatrix stereo = output_matrix(2, 0.25f, 0.75f);
    CHECK_EQ(stereo.sourceChannels, 2);
    CHECK_EQ(stereo.gains[0], 0.25f);  // left to left
    CHECK_EQ(stereo.gains[1], 0.f);
    CHECK_EQ(stereo.gains[2], 0.f);
    CHECK_EQ(stereo.gains[3], 0.75f);  // right to right
}

TEST(waveform_downsampling_and_cache_file) {
    std::vector<short> samples(1000);
    for (size_t frame = 0; frame < samples.size(); frame++)
        samples[frame] = frame < 500 ? 16384 : -16384;
    std::vector<WavePeak> peaks = waveform_peaks(samples.data(), samples.size(), 1);
    CHECK_EQ(peaks.size(), (size_t)kWaveColumns);
    CHECK_EQ(peaks[0].high, 63);  // 16384 / 258
    CHECK_EQ(peaks[0].low, 0);    // a column spans the zero line
    CHECK_EQ(peaks[kWaveColumns - 1].low, -63);
    WaveBuild build;  // fed in parts: the same columns
    wave_start(build, samples.size());
    wave_add(build, samples.data(), 300, 1);
    wave_add(build, samples.data() + 300, 700, 1);
    CHECK(wave_encode(build.peaks) == wave_encode(peaks));
    std::vector<short> stereo = {1000, -32000, 32000, 0};  // two frames, two channels
    std::vector<WavePeak> both = waveform_peaks(stereo.data(), 2, 2);
    CHECK_EQ(both[0].low, -124);  // the lowest of both channels
    CHECK_EQ(both[kWaveColumns / 2].high, 124);
    std::vector<WavePeak> back;
    CHECK(wave_decode(wave_encode(peaks), back));
    CHECK(wave_encode(back) == wave_encode(peaks));
    std::vector<uint8_t> broken = wave_encode(peaks);
    broken[4] = 99;  // another version
    CHECK(!wave_decode(broken, back));
    CHECK(!wave_decode(std::vector<uint8_t>(10, 0), back));
}

TEST(ogg_pages_give_channels_rate_and_length) {
    OggInfo info = ogg_info(ogg_head(2, 44100), ogg_tail(88200));
    CHECK(info.valid);
    CHECK_EQ(info.channels, 2);
    CHECK_EQ(info.rate, 44100);
    CHECK_EQ(info.frames, 88200u);
    CHECK_NEAR(info.seconds(), 2, 1e-9);
    CHECK_EQ(ogg_info(ogg_head(1, 22050), std::vector<uint8_t>(64, 0)).frames, 0u);  // no last page found
    std::vector<uint8_t> notVorbis = ogg_head(2, 44100);
    notVorbis[29] = 'x';
    CHECK(!ogg_info(notVorbis, ogg_tail(1)).valid);
    CHECK(!ogg_info(std::vector<uint8_t>(64, 0), ogg_tail(1)).valid);
}

TEST(search_length_and_version_keys) {
    double seconds = 0;
    CHECK(parse_seconds("2", seconds) && seconds == 2);
    CHECK(parse_seconds("2.5s", seconds) && seconds == 2.5);
    CHECK(parse_seconds("500ms", seconds) && seconds == 0.5);
    CHECK(parse_seconds("1:30", seconds) && seconds == 90);
    CHECK(parse_seconds("1:30.5", seconds) && seconds == 90.5);
    CHECK(!parse_seconds("x", seconds));
    CHECK(!parse_seconds("2m", seconds));
    CHECK(!parse_seconds(":30", seconds));
    CHECK(!parse_seconds("", seconds));
    Asset sound = sound_asset(1.5f, 2);
    AssetFacts facts;
    CHECK(search_matches(parse_search("len<2"), sound, facts));
    CHECK(search_matches(parse_search("len>=1500ms"), sound, facts));
    CHECK(!search_matches(parse_search("len>0:02"), sound, facts));
    CHECK(!search_matches(parse_search("len<2"), sound_asset(0, 0), facts));  // no audio: no length
    CHECK(!parse_search("len<long").error.empty());
    Asset texture;
    texture.kind = A_TEXTURE;
    texture.name = texture.lowerName = "rocks/granite";
    texture.file = "textures/rocks/granite.dds";
    Vfs game047, game069;
    game047.files["textures/rocks/granite.dds"] = {0, 0, 1};
    facts.vfs047 = &game047;
    facts.vfs069 = &game069;
    CHECK(search_matches(parse_search("ver:047"), texture, facts));
    CHECK(!search_matches(parse_search("ver:069"), texture, facts));         // only in the 0.47 archives
    CHECK(search_matches(parse_search("ver:047 ver:069"), texture, facts));  // one key: either
    facts.vfs047 = nullptr;
    CHECK(!search_matches(parse_search("ver:047"), texture, facts));  // no 0.47 folder: no match
}
