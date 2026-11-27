// The game's DDS textures, loaded by name and colour space.
#pragma once
#include "core/common.h"

// valid: a 2D or cube texture the editor can show; blockBytes per 4x4 block, pixelBytes for luminance;
// faceBytes: one cube face with all its levels.
struct DdsInfo {
    bool valid = false;
    uint32_t width = 0, height = 0, mips = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t blockBytes = 0, pixelBytes = 0;
    bool cube = false;
    std::string formatName;
    uint64_t faceBytes = 0;
};

// The probes' reflection cubes in one cube map array (t18); slices[i]: names[i]'s cube, -1: none.
struct ProbeCubes {
    ID3D11ShaderResourceView* srv = nullptr;
    std::vector<std::string> names;
    std::vector<int> slices;
    uint32_t mips = 0;
};

uint32_t rd32(const std::vector<uint8_t>& bytes, size_t at);
DdsInfo dds_info(const std::vector<uint8_t>& bytes);
uint64_t dds_level_bytes(const DdsInfo& info, uint32_t mip, uint32_t* rowPitch = nullptr);
ID3D11ShaderResourceView* texture_from_dds_levels(const Renderer& renderer, const std::vector<uint8_t>& bytes,
                                                  const DdsInfo& info);
bool read_small_dds(const Vfs& vfs, const std::string& path, int maxSize, std::vector<uint8_t>& out);
ID3D11ShaderResourceView* texture_from_dds(const Renderer& renderer, const std::vector<uint8_t>& bytes, bool srgb);
ID3D11ShaderResourceView* texture(Vfs& vfs, Renderer& renderer, const std::string& name, bool srgb);
void update_probe_cubes(Vfs& vfs, const Renderer& renderer, const std::vector<std::string>& names, ProbeCubes& cubes);
