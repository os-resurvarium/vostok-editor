// The game's DDS textures, loaded by name and colour space.
#include "render/textures.h"
#include "render/renderer.h"

// Little-endian; 0 when past the end.
uint32_t rd32(const std::vector<uint8_t>& bytes, size_t at) {
    uint32_t value = 0;
    if (at + 4 <= bytes.size())
        memcpy(&value, bytes.data() + at, 4);
    return value;
}

// The first 128 bytes are enough: DXT1, DXT5 and 8-bit luminance, 2D or cube; not valid for anything else.
DdsInfo dds_info(const std::vector<uint8_t>& bytes) {
    DdsInfo info;
    if (bytes.size() < 128 || memcmp(bytes.data(), "DDS ", 4))
        return info;
    info.height = rd32(bytes, 12);
    info.width = rd32(bytes, 16);
    info.mips = std::max(1u, rd32(bytes, 28));
    info.cube = (rd32(bytes, 112) & 0x200) != 0;
    const uint32_t kLuminanceFlag = 0x20000;  // DDPF_LUMINANCE
    if (!memcmp(bytes.data() + 84, "DXT1", 4)) {
        info.format = DXGI_FORMAT_BC1_UNORM;
        info.blockBytes = 8;
        info.formatName = "DXT1";
    } else if (!memcmp(bytes.data() + 84, "DXT5", 4)) {
        info.format = DXGI_FORMAT_BC3_UNORM;
        info.blockBytes = 16;
        info.formatName = "DXT5";
    } else if ((rd32(bytes, 80) & kLuminanceFlag) && rd32(bytes, 88) == 8) {
        info.format = DXGI_FORMAT_R8_UNORM;
        info.pixelBytes = 1;
        info.formatName = "L8";
    } else
        return info;
    for (uint32_t mip = 0; mip < info.mips; mip++)
        info.faceBytes += dds_level_bytes(info, mip);
    info.valid = info.width > 0 && info.height > 0;
    return info;
}
// The bytes of one mip level of a DDS texture, and the bytes of one row of its blocks or pixels (rowPitch).
uint64_t dds_level_bytes(const DdsInfo& info, uint32_t mip, uint32_t* rowPitch) {
    uint32_t width = std::max(1u, info.width >> mip);
    uint32_t height = std::max(1u, info.height >> mip);
    uint32_t pitch = info.blockBytes ? std::max(1u, (width + 3) / 4) * info.blockBytes : width * info.pixelBytes;
    uint32_t rows = info.blockBytes ? std::max(1u, (height + 3) / 4) : height;
    if (rowPitch)
        *rowPitch = pitch;
    return (uint64_t)pitch * rows;
}
// Makes a texture of every mip level of a DDS file's first face (a cube map shows its first face), whatever its size;
// null when the file is shorter than its header says.
ID3D11ShaderResourceView* texture_from_dds_levels(const Renderer& renderer, const std::vector<uint8_t>& bytes,
                                                  const DdsInfo& info) {
    if (!info.valid || bytes.size() < 128 + info.faceBytes)
        return nullptr;
    std::vector<D3D11_SUBRESOURCE_DATA> levels;
    uint64_t offset = 128;
    for (uint32_t mip = 0; mip < info.mips; mip++) {
        uint32_t pitch = 0;
        uint64_t levelBytes = dds_level_bytes(info, mip, &pitch);
        levels.push_back({bytes.data() + offset, pitch, 0});
        offset += levelBytes;
    }
    D3D11_TEXTURE2D_DESC desc{info.width,
                              info.height,
                              info.mips,
                              1,
                              info.format,
                              {1, 0},
                              D3D11_USAGE_IMMUTABLE,
                              D3D11_BIND_SHADER_RESOURCE,
                              0,
                              0};
    ID3D11Texture2D* gpuTexture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(renderer.dev->CreateTexture2D(&desc, levels.data(), &gpuTexture)))
        return nullptr;
    renderer.dev->CreateShaderResourceView(gpuTexture, nullptr, &view);
    release(gpuTexture);
    return view;
}

// Makes a texture from a DDS file (DXT1 or DXT5) without mips over renderer.maxTextureSize; returns null for other
// formats and cube maps.
ID3D11ShaderResourceView* texture_from_dds(const Renderer& renderer, const std::vector<uint8_t>& bytes, bool srgb) {
    if (bytes.size() < 128 || memcmp(bytes.data(), "DDS ", 4))
        return nullptr;
    uint32_t height = rd32(bytes, 12), width = rd32(bytes, 16), mips = std::max(1u, rd32(bytes, 28)),
             caps2 = rd32(bytes, 112);
    if (caps2 & 0x200)
        return nullptr;  // cube maps (probes): not used here
    DXGI_FORMAT fmt;
    uint32_t blockBytes;
    if (!memcmp(bytes.data() + 84, "DXT1", 4)) {
        fmt = srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
        blockBytes = 8;
    } else if (!memcmp(bytes.data() + 84, "DXT5", 4)) {
        fmt = srgb ? DXGI_FORMAT_BC3_UNORM_SRGB : DXGI_FORMAT_BC3_UNORM;
        blockBytes = 16;
    } else
        return nullptr;
    // Collect the mip levels (DXT stores 4x4 pixel blocks): skip the ones bigger than the limit and a top level
    // whose size is not a multiple of 4.
    size_t offset = 128;
    uint32_t mipWidth = width, mipHeight = height, skippedMips = 0;
    std::vector<D3D11_SUBRESOURCE_DATA> levels;
    for (uint32_t mip = 0; mip < mips; mip++) {
        uint32_t blocksWide = std::max(1u, (mipWidth + 3) / 4), blocksHigh = std::max(1u, (mipHeight + 3) / 4);
        size_t mipBytes = (size_t)blocksWide * blocksHigh * blockBytes;
        if (offset + mipBytes > bytes.size())
            break;
        if (levels.empty() && (int)std::max(mipWidth, mipHeight) > renderer.maxTextureSize && mip + 1 < mips)
            skippedMips++;  // drop oversized top mips
        else if (!levels.empty() || (mipWidth % 4 == 0 && mipHeight % 4 == 0))
            levels.push_back({bytes.data() + offset, blocksWide * blockBytes, 0});
        else
            skippedMips++;
        offset += mipBytes;
        mipWidth = std::max(1u, mipWidth / 2);
        mipHeight = std::max(1u, mipHeight / 2);
    }
    if (levels.empty())
        return nullptr;
    D3D11_TEXTURE2D_DESC td{std::max(1u, width >> skippedMips),
                            std::max(1u, height >> skippedMips),
                            (UINT)levels.size(),
                            1,
                            fmt,
                            {1, 0},
                            D3D11_USAGE_IMMUTABLE,
                            D3D11_BIND_SHADER_RESOURCE,
                            0,
                            0};
    ID3D11Texture2D* gpuTexture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(renderer.dev->CreateTexture2D(&td, levels.data(), &gpuTexture)))
        return nullptr;
    renderer.dev->CreateShaderResourceView(gpuTexture, nullptr, &view);
    release(gpuTexture);
    return view;
}

// Reads a DXT1 / DXT5 file's mip levels up to maxSize and writes them as a DDS file of their own: a thumbnail reads a
// few kilobytes instead of megabytes. Other files are read whole; false when the file is missing.
bool read_small_dds(const Vfs& vfs, const std::string& path, int maxSize, std::vector<uint8_t>& out) {
    std::vector<uint8_t> header;
    if (!vfs.read_range(path, 0, 128, header))
        return false;
    bool dxt1 = header.size() == 128 && !memcmp(header.data() + 84, "DXT1", 4);
    bool dxt5 = header.size() == 128 && !memcmp(header.data() + 84, "DXT5", 4);
    if (memcmp(header.data(), "DDS ", 4) || (!dxt1 && !dxt5) || (rd32(header, 112) & 0x200))
        return vfs.read(path, out);
    // Skip the levels over maxSize (the smallest level stays), then read the rest after a header made for it.
    uint32_t height = rd32(header, 12), width = rd32(header, 16), mips = std::max(1u, rd32(header, 28)), mip = 0;
    uint64_t offset = 128;
    for (; mip + 1 < mips && (int)std::max(width, height) > maxSize; mip++) {
        offset += (uint64_t)std::max(1u, (width + 3) / 4) * std::max(1u, (height + 3) / 4) * (dxt1 ? 8 : 16);
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    std::vector<uint8_t> levels;
    if (!vfs.read_range(path, offset, UINT64_MAX, levels))
        return false;
    uint32_t fields[3] = {height, width, mips - mip};
    memcpy(header.data() + 12, fields, 8);
    memcpy(header.data() + 28, fields + 2, 4);
    out = std::move(header);
    out.insert(out.end(), levels.begin(), levels.end());
    return true;
}

// Cached, from textures/<name>.dds; null when missing. While renderer.maxTextureSize is small (thumbnails) only
// the mip levels up to it are read.
ID3D11ShaderResourceView* texture(Vfs& vfs, Renderer& renderer, const std::string& name, bool srgb) {
    if (name.empty())
        return nullptr;
    std::string key = name + (srgb ? "#s" : "#l");
    auto it = renderer.textures.find(key);
    if (it != renderer.textures.end())
        return it->second;
    std::vector<uint8_t> bytes;
    std::string path = "textures/" + name + ".dds";
    bool found = renderer.maxTextureSize < kMaxTextureSize ? read_small_dds(vfs, path, renderer.maxTextureSize, bytes)
                                                           : vfs.read(path, bytes);
    ID3D11ShaderResourceView* view = found ? texture_from_dds(renderer, bytes, srgb) : nullptr;
    return renderer.textures[key] = view;
}

// A probe cube's file and header.
struct CubeFile {
    std::vector<uint8_t> bytes;
    DdsInfo info;
};
// Reads the probe cubes of the names, each file once; fills cubes.slices (the index into the returned files, -1: no
// readable DXT5 cube) and returns the files.
static std::vector<CubeFile> read_probe_cubes(Vfs& vfs, const std::vector<std::string>& names, ProbeCubes& cubes) {
    std::vector<CubeFile> files;
    std::unordered_map<std::string, int> sliceOf;
    for (const std::string& name : names) {
        auto known = sliceOf.find(name);
        if (known != sliceOf.end()) {
            cubes.slices.push_back(known->second);
            continue;
        }
        CubeFile file;
        if (!name.empty() && vfs.read("textures/environment_probes/" + name + ".dds", file.bytes))
            file.info = dds_info(file.bytes);
        const DdsInfo& info = file.info;
        bool fits = info.valid && info.cube && info.format == DXGI_FORMAT_BC3_UNORM && info.width == info.height &&
                    file.bytes.size() >= 128 + 6 * info.faceBytes;
        int slice = fits ? (int)files.size() : -1;
        if (fits)
            files.push_back(std::move(file));
        sliceOf[name] = slice;
        cubes.slices.push_back(slice);
    }
    return files;
}
// Makes the cube map array of the probes' reflection cubes (textures/environment_probes/<name>.dds) for the names, one
// per probe; again only when the names change. The array has the smallest cube's size: a larger cube gives its mips
// from that size down (the cubes' mip chains all end at 4 px: the shipped ones are 256 px with 7 mips, the editor's
// bakes 64 px and up). A cube whose chain does not reach down that far gets no slice: its probe reflects nothing.
void update_probe_cubes(Vfs& vfs, const Renderer& renderer, const std::vector<std::string>& names, ProbeCubes& cubes) {
    if (cubes.srv && cubes.names == names)
        return;
    release(cubes.srv);
    cubes = ProbeCubes{};
    cubes.names = names;
    std::vector<CubeFile> files = read_probe_cubes(vfs, names, cubes);
    if (files.empty())
        return;
    const DdsInfo* smallest = &files[0].info;
    for (const CubeFile& file : files)
        if (file.info.width < smallest->width)
            smallest = &file.info;
    uint32_t size = smallest->width;
    cubes.mips = smallest->mips;
    // The DDS cube holds face after face, each with its mips: the order of a cube array's subresources.
    std::vector<D3D11_SUBRESOURCE_DATA> levels;
    for (const CubeFile& file : files) {
        uint32_t skipped = 0;
        while ((file.info.width >> skipped) > size)
            skipped++;
        uint64_t offset = 128;
        for (int face = 0; face < 6; face++)
            for (uint32_t mip = 0; mip < file.info.mips; mip++) {
                uint32_t pitch = 0;
                uint64_t levelBytes = dds_level_bytes(file.info, mip, &pitch);
                if (mip >= skipped && mip - skipped < cubes.mips)
                    levels.push_back({file.bytes.data() + offset, pitch, 0});
                offset += levelBytes;
            }
    }
    if (levels.size() != files.size() * 6 * cubes.mips)
        return;  // shortcut: a cube with fewer levels below the array's size spoils the array; none ships like that
    D3D11_TEXTURE2D_DESC desc{size,
                              size,
                              cubes.mips,
                              (UINT)files.size() * 6,
                              DXGI_FORMAT_BC3_UNORM,
                              {1, 0},
                              D3D11_USAGE_IMMUTABLE,
                              D3D11_BIND_SHADER_RESOURCE,
                              0,
                              D3D11_RESOURCE_MISC_TEXTURECUBE};
    ID3D11Texture2D* cubeArray = nullptr;
    if (FAILED(renderer.dev->CreateTexture2D(&desc, levels.data(), &cubeArray)))
        return;
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_BC3_UNORM;
    viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
    viewDesc.TextureCubeArray.MipLevels = cubes.mips;
    viewDesc.TextureCubeArray.NumCubes = (UINT)files.size();
    renderer.dev->CreateShaderResourceView(cubeArray, &viewDesc, &cubes.srv);
    release(cubeArray);
}
