// Binary configs start from a small shipped model's own files, so every key the game expects is there.
// Engine space: left handed, y up, metres, triangles clockwise from the front.
// shortcut: converted_model chunk 110 (a per-surface number of unknown meaning) is written as 10, and the last six
// floats of chunk 114 as 1 (the first six are measured: projected area / bounding box face area per axis direction);
// revisit if imported models show LOD or culling trouble in the game.
#include "game/model_write.h"
#include "app/editor.h"
#include "core/settings.h"
#include "game/imported_model.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/textures.h"
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "windowscodecs.lib")

static const char* kImpTemplateModel = "props/cover/plywood_01";
static const char* kImpTemplateMaterial = "props/cover/plywood";

// A surface named game_<material path, "__" for "/"> uses the game's own material instance, e.g.
// game_water__water_l11_outdoor; returns that material path.
static std::string imp_game_material(const std::string& surface) {
    std::string path = surface.substr(5);
    for (size_t at; (at = path.find("__")) != std::string::npos;)
        path.replace(at, 2, "/");
    return path;
}

// Uncompressed or RLE, true colour or grey.
static bool img_tga(const std::vector<uint8_t>& fileBytes, Img& image) {
    if (fileBytes.size() < 18)
        return false;
    int idLength = fileBytes[0];
    int type = fileBytes[2];
    int width = fileBytes[12] | fileBytes[13] << 8;
    int height = fileBytes[14] | fileBytes[15] << 8;
    int bitsPerPixel = fileBytes[16];
    int descriptor = fileBytes[17];
    if ((type != 2 && type != 10 && type != 3 && type != 11) || width <= 0 || height <= 0 ||
        (bitsPerPixel != 8 && bitsPerPixel != 24 && bitsPerPixel != 32))
        return false;
    size_t at = 18 + idLength;
    int bytesPerPixel = bitsPerPixel / 8;
    image.width = width;
    image.height = height;
    image.pixels.assign((size_t)width * height * 4, 255);
    image.alpha = false;

    // Stores one source pixel (grey, BGR or BGRA) as BGRA.
    auto put = [&](size_t pixel, const uint8_t* source) {
        uint8_t* dest = &image.pixels[pixel * 4];
        if (bytesPerPixel == 1) {
            dest[0] = dest[1] = dest[2] = source[0];
        } else {
            dest[0] = source[0];
            dest[1] = source[1];
            dest[2] = source[2];
            if (bytesPerPixel == 4) {
                dest[3] = source[3];
                if (source[3] < 250)
                    image.alpha = true;
            }
        }
    };

    // Read the pixels: types 2 and 3 are stored plainly, 10 and 11 run-length encoded.
    size_t pixel = 0;
    size_t total = (size_t)width * height;
    if (type == 2 || type == 3) {
        if (at + total * bytesPerPixel > fileBytes.size())
            return false;
        for (; pixel < total; pixel++)
            put(pixel, &fileBytes[at + pixel * bytesPerPixel]);
    } else
        while (pixel < total) {
            // Each packet: a header byte (top bit: repeat one pixel, else copy pixels), then the pixel data.
            if (at >= fileBytes.size())
                return false;
            int header = fileBytes[at++];
            int count = (header & 127) + 1;
            if (header & 128) {
                if (at + bytesPerPixel > fileBytes.size())
                    return false;
                for (int repeat = 0; repeat < count && pixel < total; repeat++)
                    put(pixel++, &fileBytes[at]);
                at += bytesPerPixel;
            } else {
                if (at + (size_t)count * bytesPerPixel > fileBytes.size())
                    return false;
                for (int copy = 0; copy < count && pixel < total; copy++) {
                    put(pixel++, &fileBytes[at]);
                    at += bytesPerPixel;
                }
            }
        }

    // A bottom-up file: flip the rows.
    if (!(descriptor & 0x20))
        for (int row = 0; row < height / 2; row++)
            for (int byteAt = 0; byteAt < width * 4; byteAt++)
                std::swap(image.pixels[(size_t)row * width * 4 + byteAt],
                          image.pixels[(size_t)(height - 1 - row) * width * 4 + byteAt]);
    return true;
}
// PNG, JPEG, BMP, TIFF or GIF through WIC.
static bool img_wic(const std::vector<uint8_t>& fileBytes, Img& image) {
    static IWICImagingFactory* factory = nullptr;
    if (!factory) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
            return false;
    }

    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;
    if (SUCCEEDED(factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory((BYTE*)fileBytes.data(), (DWORD)fileBytes.size())) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                        WICBitmapPaletteTypeCustom))) {
        UINT width = 0;
        UINT height = 0;
        converter->GetSize(&width, &height);
        if (width && height && width <= 16384 && height <= 16384) {
            image.width = (int)width;
            image.height = (int)height;
            image.pixels.resize((size_t)width * height * 4);
            ok = SUCCEEDED(converter->CopyPixels(nullptr, width * 4, (UINT)image.pixels.size(), image.pixels.data()));
        }
    }
    if (converter)
        converter->Release();
    if (frame)
        frame->Release();
    if (decoder)
        decoder->Release();
    if (stream)
        stream->Release();

    if (ok) {
        image.alpha = false;
        for (size_t alphaAt = 3; alphaAt < image.pixels.size(); alphaAt += 4)
            if (image.pixels[alphaAt] < 250) {
                image.alpha = true;
                break;
            }
    }
    return ok;
}
// A box filter (average of the covered pixels) down, nearest pixel up.
void img_resize(Img& image, int width, int height) {
    if (width == image.width && height == image.height)
        return;
    std::vector<uint8_t> out((size_t)width * height * 4);
    for (int row = 0; row < height; row++)
        for (int column = 0; column < width; column++) {
            // The source rectangle this output pixel covers (at least one pixel).
            float srcLeft = column * (float)image.width / width;
            float srcRight = (column + 1) * (float)image.width / width;
            float srcTop = row * (float)image.height / height;
            float srcBottom = (row + 1) * (float)image.height / height;
            int left = (int)srcLeft;
            int right = std::max(left + 1, (int)ceilf(srcRight));
            int top = (int)srcTop;
            int bottom = std::max(top + 1, (int)ceilf(srcBottom));
            unsigned sum[4] = {0, 0, 0, 0};
            unsigned samples = 0;
            for (int sourceY = top; sourceY < bottom && sourceY < image.height; sourceY++)
                for (int sourceX = left; sourceX < right && sourceX < image.width; sourceX++) {
                    const uint8_t* pixel = &image.pixels[((size_t)sourceY * image.width + sourceX) * 4];
                    for (int channel = 0; channel < 4; channel++)
                        sum[channel] += pixel[channel];
                    samples++;
                }
            for (int channel = 0; channel < 4; channel++)
                out[((size_t)row * width + column) * 4 + channel] = (uint8_t)(samples ? sum[channel] / samples : 0);
        }
    image.pixels.swap(out);
    image.width = width;
    image.height = height;
}
// From words in a material name; false when no word matches.
static bool imp_surface_guess(const std::string& material, std::string& name, int& id) {
    std::string low = material;
    for (auto& letter : low)
        letter = (char)tolower((unsigned char)letter);
    static const struct {
        const char* words;
        const char* name;
        int id;
    } kGuess[] = {{"glass|window|windshield", "glass", 29},
                  {"car_|vehicle|truck", "metal_car", 46},
                  {"metal|steel|iron|rust|alumin|tin_|pipe", "metall_thin", 17},
                  {"bark|trunk|leaf|leaves|foliage|branch|tree", "wood_tree", 43},
                  {"wood|plank|timber|log_", "wood_thin", 35},
                  {"brick", "brick", 31},
                  {"asphalt|road|tarmac", "asphalt", 20},
                  {"gravel|pebble", "gravel", 22},
                  {"sand", "sand", 77},
                  {"grass|lawn|moss", "grass", 25},
                  {"dirt|ground|soil|mud|terrain", "ground", 9},
                  {"rock|stone|marble|cliff|granite", "stone", 21},
                  {"concrete|cement|plaster|tile|floor|wall|ceiling", "concrete", 19},
                  {"fabric|cloth|curtain|carpet|banner|textile|cushion", "cloth", 33},
                  {"plastic", "plastic", 28},
                  {"rubber|tire|tyre", "rubber", 34}};
    // The first entry with a word found in the name wins; words are separated by '|'.
    for (auto& guess : kGuess) {
        std::string words = guess.words;
        size_t from = 0;
        while (from <= words.size()) {
            size_t bar = words.find('|', from);
            std::string word = words.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
            if (!word.empty() && low.find(word) != std::string::npos) {
                name = guess.name;
                id = guess.id;
                return true;
            }
            if (bar == std::string::npos)
                break;
            from = bar + 1;
        }
    }
    return false;
}

// Tells whether an image's alpha is a cutout (leaves, fences): almost only fully clear or fully solid pixels.
// Smoothness kept in the alpha channel has gradients instead.
static bool img_cutout(const Img& image) {
    size_t extreme = 0;
    size_t clear = 0;
    size_t total = image.pixels.size() / 4;
    for (size_t alphaAt = 3; alphaAt < image.pixels.size(); alphaAt += 4) {
        uint8_t alpha = image.pixels[alphaAt];
        if (alpha < 16 || alpha > 240)
            extreme++;
        if (alpha < 128)
            clear++;
    }
    return total && extreme > total * 9 / 10 && clear > total / 20;
}

// src: a file path, or "#<k>" for the scene's k-th embedded image; resized to powers of two, at most maxSize.
bool img_load(const ImpScene& scene, const std::string& src, Img& image, int maxSize) {
    std::vector<uint8_t> fileBytes;
    if (src.empty())
        return false;
    if (src[0] == '#') {
        size_t index = (size_t)atoi(src.c_str() + 1);
        if (index >= scene.embedded.size())
            return false;
        fileBytes = scene.embedded[index];
    } else {
        FILE* file = _wfopen(fs::u8path(src).c_str(), L"rb");
        if (!file)
            return false;
        _fseeki64(file, 0, SEEK_END);
        fileBytes.resize((size_t)_ftelli64(file));
        _fseeki64(file, 0, SEEK_SET);
        fileBytes.resize(fread(fileBytes.data(), 1, fileBytes.size(), file));
        fclose(file);
    }

    // Decode it, then round each side down to a power of two (at least 4).
    if (!img_wic(fileBytes, image) && !img_tga(fileBytes, image))
        return false;
    auto pow2 = [&](int size) {
        int power = 4;
        while (power * 2 <= size && power * 2 <= maxSize)
            power *= 2;
        return power;
    };
    img_resize(image, pow2(image.width), pow2(image.height));
    return true;
}

// DXT1 / DXT5 block compression: each 4 x 4 block of pixels is stored as two end colours and a 2-bit choice per pixel
// between four colours on the line between them. Range fit: the end colours are the corners of the block's colour
// bounding box.
void bc1_block(const uint8_t px[16][4], uint8_t* out) {
    int lowest[3] = {255, 255, 255};
    int highest[3] = {0, 0, 0};
    for (int texel = 0; texel < 16; texel++)
        for (int channel = 0; channel < 3; channel++) {
            lowest[channel] = std::min(lowest[channel], (int)px[texel][channel]);
            highest[channel] = std::max(highest[channel], (int)px[texel][channel]);
        }
    auto to565 = [](const int* bgr) {
        return (uint16_t)(((bgr[2] * 31 + 127) / 255) << 11 | ((bgr[1] * 63 + 127) / 255) << 5 |
                          ((bgr[0] * 31 + 127) / 255));
    };
    uint16_t color0 = to565(highest);
    uint16_t color1 = to565(lowest);
    if (color0 < color1)
        std::swap(color0, color1);

    uint32_t bits = 0;
    if (color0 != color1) {
        auto from565 = [](uint16_t packed, int* bgr) {
            bgr[2] = ((packed >> 11) & 31) * 255 / 31;
            bgr[1] = ((packed >> 5) & 63) * 255 / 63;
            bgr[0] = (packed & 31) * 255 / 31;
        };
        int palette[4][3];
        from565(color0, palette[0]);
        from565(color1, palette[1]);
        for (int channel = 0; channel < 3; channel++) {
            palette[2][channel] = (2 * palette[0][channel] + palette[1][channel]) / 3;
            palette[3][channel] = (palette[0][channel] + 2 * palette[1][channel]) / 3;
        }
        for (int texel = 0; texel < 16; texel++) {
            int best = 0;
            int bestDistance = INT_MAX;
            for (int entry = 0; entry < 4; entry++) {
                int distance = 0;
                for (int channel = 0; channel < 3; channel++) {
                    int diff = px[texel][channel] - palette[entry][channel];
                    distance += diff * diff;
                }
                if (distance < bestDistance) {
                    bestDistance = distance;
                    best = entry;
                }
            }
            bits |= (uint32_t)best << (2 * texel);
        }
    }
    memcpy(out, &color0, 2);
    memcpy(out + 2, &color1, 2);
    memcpy(out + 4, &bits, 4);
}
// The alpha half of DXT5: two end values and a 3-bit choice per pixel.
void bc3_alpha(const uint8_t px[16][4], uint8_t* out) {
    int alpha0 = 0;
    int alpha1 = 255;
    for (int texel = 0; texel < 16; texel++) {
        alpha0 = std::max(alpha0, (int)px[texel][3]);
        alpha1 = std::min(alpha1, (int)px[texel][3]);
    }
    out[0] = (uint8_t)alpha0;
    out[1] = (uint8_t)alpha1;
    uint64_t bits = 0;
    if (alpha0 != alpha1) {
        int palette[8] = {alpha0, alpha1};
        for (int entry = 1; entry < 7; entry++)
            palette[entry + 1] = ((7 - entry) * alpha0 + entry * alpha1) / 7;
        for (int texel = 0; texel < 16; texel++) {
            int best = 0;
            int bestDistance = 999;
            for (int entry = 0; entry < 8; entry++) {
                int distance = abs(px[texel][3] - palette[entry]);
                if (distance < bestDistance) {
                    bestDistance = distance;
                    best = entry;
                }
            }
            bits |= (uint64_t)best << (3 * texel);
        }
    }
    memcpy(out + 2, &bits, 6);
}
// Laid out like the game's own textures: mips down to 4 pixels, pitch = data size, one closing byte (0x01 in every
// shipped file; meaning unknown); imp_texture writes the <name>.options beside it.
std::vector<uint8_t> dds_encode(Img image, bool dxt5) {
    std::vector<uint8_t> body;
    int mips = 0;
    int width = image.width;
    int height = image.height;
    for (;;) {
        int blocksWide = std::max(1, (image.width + 3) / 4);
        int blocksHigh = std::max(1, (image.height + 3) / 4);
        size_t at = body.size();
        body.resize(at + (size_t)blocksWide * blocksHigh * (dxt5 ? 16 : 8));
        for (int blockY = 0; blockY < blocksHigh; blockY++)
            for (int blockX = 0; blockX < blocksWide; blockX++) {
                // Gather the block's 16 pixels (edge pixels repeat past the border).
                uint8_t texels[16][4];
                for (int texel = 0; texel < 16; texel++) {
                    int column = std::min(blockX * 4 + (texel & 3), image.width - 1);
                    int row = std::min(blockY * 4 + (texel >> 2), image.height - 1);
                    memcpy(texels[texel], &image.pixels[((size_t)row * image.width + column) * 4], 4);
                }
                uint8_t* block = &body[at + ((size_t)blockY * blocksWide + blockX) * (dxt5 ? 16 : 8)];
                if (dxt5) {
                    bc3_alpha(texels, block);
                    bc1_block(texels, block + 8);
                } else
                    bc1_block(texels, block);
            }
        mips++;
        if (std::min(image.width, image.height) <= 4)
            break;
        img_resize(image, std::max(1, image.width / 2), std::max(1, image.height / 2));
    }

    std::vector<uint8_t> out(128, 0);
    uint32_t* header = (uint32_t*)out.data();
    body.push_back(1);
    memcpy(out.data(), "DDS ", 4);
    header[1] = 124;
    header[2] = 0xA100F;
    header[3] = (uint32_t)height;
    header[4] = (uint32_t)width;
    header[5] = (uint32_t)body.size();
    header[7] = (uint32_t)mips;
    header[19] = 32;
    header[20] = 4;
    memcpy(out.data() + 84, dxt5 ? "DXT5" : "DXT1", 4);
    header[27] = 0x401008;
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// For cut-out colour textures: gives the fully transparent pixels the colour of the nearest visible ones (push-pull
// over an alpha-weighted pyramid); else smaller mips average the clear colour into the leaves (pale far crowns).
void img_fill_transparent(Img& image) {
    // One pyramid level: alpha-weighted r g b and the weight.
    struct Level {
        int width, height;
        std::vector<float> rgbw;
    };
    std::vector<Level> levels(1);
    levels[0] = {image.width, image.height, std::vector<float>((size_t)image.width * image.height * 4)};
    for (size_t pixel = 0; pixel < (size_t)image.width * image.height; pixel++) {
        float alpha = image.pixels[pixel * 4 + 3] / 255.f;
        for (int channel = 0; channel < 3; channel++)
            levels[0].rgbw[pixel * 4 + channel] = image.pixels[pixel * 4 + channel] * alpha;
        levels[0].rgbw[pixel * 4 + 3] = alpha;
    }

    // Push: each coarser level holds the sums of 2 x 2 pixels of the finer one.
    while (levels.back().width > 1 || levels.back().height > 1) {
        const Level& fine = levels.back();
        Level coarse{std::max(1, fine.width / 2), std::max(1, fine.height / 2), {}};
        coarse.rgbw.assign((size_t)coarse.width * coarse.height * 4, 0);
        for (int row = 0; row < fine.height; row++)
            for (int column = 0; column < fine.width; column++) {
                size_t from = ((size_t)row * fine.width + column) * 4;
                size_t to = ((size_t)std::min(row / 2, coarse.height - 1) * coarse.width +
                             std::min(column / 2, coarse.width - 1)) *
                            4;
                for (int channel = 0; channel < 4; channel++)
                    coarse.rgbw[to + channel] += fine.rgbw[from + channel];
            }
        levels.push_back(std::move(coarse));
    }

    // Pull: an empty pixel takes its parent's colour, with a tiny weight.
    for (size_t levelIndex = levels.size() - 1; levelIndex-- > 0;) {
        Level& fine = levels[levelIndex];
        const Level& coarse = levels[levelIndex + 1];
        for (int row = 0; row < fine.height; row++)
            for (int column = 0; column < fine.width; column++) {
                float* texel = &fine.rgbw[((size_t)row * fine.width + column) * 4];
                if (texel[3] > 1e-4f)
                    continue;
                const float* parent = &coarse.rgbw[((size_t)std::min(row / 2, coarse.height - 1) * coarse.width +
                                                    std::min(column / 2, coarse.width - 1)) *
                                                   4];
                if (parent[3] <= 1e-6f)
                    continue;
                for (int channel = 0; channel < 3; channel++)
                    texel[channel] = parent[channel] / parent[3] * 1e-4f;
                texel[3] = 1e-4f;
            }
    }

    // Write the colours back into the fully transparent pixels.
    for (size_t pixel = 0; pixel < (size_t)image.width * image.height; pixel++) {
        if (image.pixels[pixel * 4 + 3] != 0)
            continue;
        const float* texel = &levels[0].rgbw[pixel * 4];
        if (texel[3] > 0)
            for (int channel = 0; channel < 3; channel++)
                image.pixels[pixel * 4 + channel] = (uint8_t)std::clamp(texel[channel] / texel[3] + 0.5f, 0.f, 255.f);
    }
}

// The options are copied from a shipped texture of the same kind (0.47 and 0.69 keep them in different layouts):
// 0 = colour (DXT5, sRGB), 1 = normal map (DXT5nm), 2 = grey data (DXT1, linear).
void imp_texture(const Settings& settings, const Vfs& vfs, const std::string& name, const Img& source, int kind) {
    static const char* templates[3] = {"textures/props/covers/plywood.options",
                                       "textures/props/covers/plywood_nmap.options",
                                       "textures/props/covers/plywood_spec.options"};
    Img image = source;
    if (kind == 0 && image.alpha)
        img_fill_transparent(image);
    // Colour without transparency needs no alpha channel: DXT1 is half the size of DXT5.
    overlay_write(settings, "textures/" + name + ".dds", dds_encode(image, kind == 1 || (kind == 0 && image.alpha)));
    std::vector<uint8_t> optionsBytes;
    if (!vfs.read(templates[kind], optionsBytes, false))
        return;
    // The options must name the DDS's own format: the colour template says DXT5, and the game reads DXT1 blocks as
    // DXT5 (noise on every opaque surface).
    if (kind == 0 && !image.alpha) {
        try {
            bc::Node options = bc::load(optionsBytes);
            if (bc::Node* format = options.get("options.format")) {
                format->set_text("DXT1");
                optionsBytes = bc::dump(options);
            }
        } catch (const std::exception&) {
        }
    }
    overlay_write(settings, "textures/" + name + ".options", optionsBytes);
}
bool overlay_write(const Settings& settings, const std::string& path, const std::vector<uint8_t>& bytes) {
    fs::path out = settings.overlay / fs::u8path(path);
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    FILE* file = _wfopen(out.c_str(), L"wb");
    if (!file)
        return false;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    fclose(file);
    return ok;
}
static void chunk(std::vector<uint8_t>& out, uint32_t type, const void* data, size_t size) {
    uint32_t header[2] = {type, (uint32_t)size};
    out.insert(out.end(), (uint8_t*)header, (uint8_t*)header + 8);
    out.insert(out.end(), (const uint8_t*)data, (const uint8_t*)data + size);
}
// Packs a unit direction into one float, 8 bits per axis (the inverse of unpack_dir).
float pack_dir(const float* dir) {
    int quantized[3];
    for (int axis = 0; axis < 3; axis++)
        quantized[axis] = std::clamp((int)lroundf((dir[axis] + 1) * 128), 0, 255);
    return (quantized[0] * 65536 + quantized[1] * 256 + quantized[2]) / 16777216.f;
}
// table.key.value, only when the table has the key.
static void set_param(bc::Node* table, const char* key, const std::string& text) {
    if (bc::Node* entry = table ? table->child(key) : nullptr)
        if (bc::Node* valueNode = entry->child("value"))
            valueNode->set_text(text);
}
// Whatever type (bool, int or float) the template stores it as.
static void set_param(bc::Node* table, const char* key, bool on) {
    if (bc::Node* entry = table ? table->child(key) : nullptr)
        if (bc::Node* valueNode = entry->child("value")) {
            if (valueNode->kind() == bc::BOOL)
                valueNode->val = on;
            else if (valueNode->kind() == bc::INT)
                valueNode->val = on;
            else
                valueNode->set_float(on ? 1.f : 0.f);
        }
}
static void set_param_float(bc::Node* table, const char* key, float number) {
    if (bc::Node* entry = table ? table->child(key) : nullptr)
        if (bc::Node* valueNode = entry->child("value"))
            valueNode->set_float(number);
}
static std::string imp_layered_bump(const Vfs& vfs, const std::string& albedo) {
    for (const char* suffix : {"_alb", "_a", ""}) {
        size_t suffixLength = strlen(suffix);
        if (albedo.size() < suffixLength || albedo.compare(albedo.size() - suffixLength, suffixLength, suffix) != 0)
            continue;
        std::string bump = albedo.substr(0, albedo.size() - suffixLength) + "_bump";
        if (vfs.exists("textures/" + bump + ".dds"))
            return bump;
    }
    return "";
}
// The mask is sampled at uv x mask factor; layer 0 takes 1 - (r + g + b + a), layers 1-4 take r, g, b, a. The
// option set stays as shipped: the game has the pixel shader compiled for that set only, any other crashed it.
static std::string imp_layered_material(const Settings& settings, const Vfs& vfs, const std::string& matPath,
                                        const ImpSurf& surface) {
    std::vector<uint8_t> data;
    std::vector<uint8_t> options;
    if (!vfs.read("material_instances/terrain/level_11_terrain.material", data, false))
        return "the game's layered terrain material (terrain/level_11_terrain) is missing";
    bc::Node material;
    try {
        material = bc::load(data);
    } catch (...) {
        return "the game's layered terrain material cannot be read";
    }
    bc::Node* effect = material.get("material.g_stage.effect");
    if (!effect || surface.layers.empty())
        return "the layered terrain material has no effect table";

    overlay_write(settings, "textures/" + matPath + "_mask.dds", dds_encode(surface.layerMask, true));
    if (vfs.read("textures/level/11/terrain/textures_blend_mask.options", options, false))
        overlay_write(settings, "textures/" + matPath + "_mask.options", options);

    // As an int where the template stores an int.
    auto number = [&](const std::string& key, float value) {
        if (bc::Node* entry = effect->child(key.c_str()))
            if (bc::Node* valueNode = entry->child("value")) {
                if (valueNode->kind() == bc::INT && value == floorf(value))
                    valueNode->val = (uint32_t)(int)value;
                else
                    valueNode->set_float(value);
            }
    };
    set_param(effect, "texture_layer_mask", matPath + "_mask");
    number("layer_mask_tile_factor", surface.layerMaskTile);
    set_param(effect, "invert_layer_mask_tile_factor", false);
    number("layer_count", 5);
    number("parallax_type", 1);
    number("parallax_layer", 1);
    set_param(effect, "use_height_blending", false);

    static const std::string stone =
        "tiled/megascans/terrain/ground_stone_01/ground_stone_01";  // fills a texture a layer lacks
    for (size_t layerIndex = 0; layerIndex < 5; layerIndex++) {
        // An unused layer repeats the last one (its weight is 0).
        const ImpSurf::Layer& layer = surface.layers[std::min(layerIndex, surface.layers.size() - 1)];
        std::string prefix = "layer_" + std::to_string(layerIndex) + "_";
        set_param(effect, (prefix + "texture_albedo").c_str(), layer.albedo);
        set_param(effect, (prefix + "use_albedo_texture").c_str(), true);
        set_param(effect, (prefix + "texture_normal").c_str(), layer.normal.empty() ? stone + "_nmap" : layer.normal);
        set_param(effect, (prefix + "use_normal_map").c_str(), true);
        set_param(effect, (prefix + "texture_smoothness").c_str(),
                  layer.smoothness.empty() ? stone + "_smap" : layer.smoothness);
        set_param(effect, (prefix + "use_smoothness_texture").c_str(), true);
        if (layer.smoothness.empty())
            number(prefix + "max_smoothness", 0);  // a borrowed texture: the layer stays matt
        set_param(effect, (prefix + "use_height_map").c_str(), layerIndex == 1);
        if (layerIndex == 1) {
            std::string bump = imp_layered_bump(vfs, layer.albedo);
            set_param(effect, (prefix + "texture_height").c_str(), bump.empty() ? stone + "_bump" : bump);
            // No height map of its own: next to flat (0 would switch the option off).
            number(prefix + "height_scale_factor", bump.empty() ? 0.02f : 1.f);
        }
        number(prefix + "tile_factor", layer.tile);
        set_param(effect, ("invert_" + prefix + "tile_factor").c_str(), false);
        if (bc::Node* entry = effect->child((prefix + "albedo_color").c_str()))
            if (bc::Node* valueNode = entry->child("value"))
                if (valueNode->vec() && valueNode->float_count() >= 3)
                    memcpy(valueNode->floats(), layer.color, 12);
    }
    overlay_write(settings, "material_instances/" + matPath + ".material", bc::dump(material));
    return "";
}
void set_vec3(bc::Node* table, const char* key, const float* values) {
    if (bc::Node* entry = table ? table->child(key) : nullptr)
        if (entry->vec() && entry->float_count() >= 3)
            memcpy(entry->floats(), values, 12);
}

// The directions of the texture's u and v on the surface, needed for normal maps.
static void imp_tangents(const ImpSurf& surface, std::vector<XMFLOAT3>& tangents, std::vector<XMFLOAT3>& bitangents) {
    // Sum each triangle's u and v directions into its corners.
    tangents.assign(surface.vertices.size(), {0, 0, 0});
    bitangents.assign(surface.vertices.size(), {0, 0, 0});
    for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3) {
        const ImpVert& vertA = surface.vertices[surface.indices[tri]];
        const ImpVert& vertB = surface.vertices[surface.indices[tri + 1]];
        const ImpVert& vertC = surface.vertices[surface.indices[tri + 2]];
        float edge1[3];
        float edge2[3];
        for (int axis = 0; axis < 3; axis++) {
            edge1[axis] = vertB.position[axis] - vertA.position[axis];
            edge2[axis] = vertC.position[axis] - vertA.position[axis];
        }
        float du1 = vertB.uv[0] - vertA.uv[0];
        float dv1 = vertB.uv[1] - vertA.uv[1];
        float du2 = vertC.uv[0] - vertA.uv[0];
        float dv2 = vertC.uv[1] - vertA.uv[1];
        float det = du1 * dv2 - du2 * dv1;
        if (fabsf(det) < 1e-12f)
            continue;
        float inverseDet = 1 / det;
        for (int corner = 0; corner < 3; corner++) {
            uint32_t vertexIndex = surface.indices[tri + corner];
            float* tangent = &tangents[vertexIndex].x;
            float* bitangent = &bitangents[vertexIndex].x;
            for (int axis = 0; axis < 3; axis++) {
                tangent[axis] += (edge1[axis] * dv2 - edge2[axis] * dv1) * inverseDet;
                bitangent[axis] += (edge2[axis] * du1 - edge1[axis] * du2) * inverseDet;
            }
        }
    }

    // Make the tangent square to the normal; the bitangent is their cross product, on the side the sum pointed to.
    for (size_t vertexIndex = 0; vertexIndex < surface.vertices.size(); vertexIndex++) {
        XMVECTOR normal = XMVector3Normalize(XMLoadFloat3((const XMFLOAT3*)surface.vertices[vertexIndex].normal));
        XMVECTOR tangent = XMLoadFloat3(&tangents[vertexIndex]);
        XMVECTOR bitangentSum = XMLoadFloat3(&bitangents[vertexIndex]);
        tangent = tangent - normal * XMVector3Dot(normal, tangent);
        if (XMVectorGetX(XMVector3LengthSq(tangent)) < 1e-10f)
            tangent = XMVector3Cross(normal, fabsf(XMVectorGetY(normal)) < 0.9f ? XMVectorSet(0, 1, 0, 0)
                                                                                : XMVectorSet(1, 0, 0, 0));
        tangent = XMVector3Normalize(tangent);
        XMVECTOR bitangent = XMVector3Cross(normal, tangent);
        if (XMVectorGetX(XMVector3Dot(bitangent, bitangentSum)) < 0)
            bitangent = -bitangent;
        XMStoreFloat3(&tangents[vertexIndex], tangent);
        XMStoreFloat3(&bitangents[vertexIndex], bitangent);
    }
}
// Read from the template's own file: direction vectors as 0.69's packed floats or as 0.47's three BGRA8 vectors
// (z, y, x, w), and the chunk ids of the bounds (72 bytes: 114, 0.47: 113) and density (4 bytes).
struct ImpFormat {
    bool bytes = false;
    uint8_t fourth[3] = {0, 0, 0};  // 0.47: the w byte of each of the three vectors
    uint32_t boundsChunk = 114, densityChunk = 110;
};
static ImpFormat imp_format(const std::vector<uint8_t>& tmpl) {
    ImpFormat format;
    size_t offset = 0;
    while (offset + 8 <= tmpl.size()) {
        uint32_t type = rd32(tmpl, offset);
        uint32_t size = rd32(tmpl, offset + 4);
        if (size > tmpl.size() - offset - 8)
            break;
        if (type == 3 && size >= 4 + 28) {
            // The vertex chunk: packed floats lie in 0..1; anything else means bytes.
            float packed[3];
            memcpy(packed, &tmpl[offset + 12 + 12], 12);
            for (float value : packed)
                if (!(value >= 0.f && value <= 1.f))
                    format.bytes = true;
            if (format.bytes)
                for (int vectorIndex = 0; vectorIndex < 3; vectorIndex++)
                    format.fourth[vectorIndex] = tmpl[offset + 12 + 12 + 4 * vectorIndex + 3];
        } else if (size == 72)
            format.boundsChunk = type;
        else if (size == 4 && type != 3 && type != 4)
            format.densityChunk = type;
        offset += 8 + size;
    }
    return format;
}
// Vertices, indices, density and bounds chunks; also returns the bounding box.
static std::vector<uint8_t> imp_converted_model(const ImpSurf& surface, XMFLOAT3& boxMin, XMFLOAT3& boxMax,
                                                const ImpFormat& fmt = ImpFormat()) {
    // Vertices: 28 bytes each = position, normal / tangent / bitangent, uv as two half floats.
    std::vector<XMFLOAT3> tangents;
    std::vector<XMFLOAT3> bitangents;
    imp_tangents(surface, tangents, bitangents);
    std::vector<uint8_t> vertexBytes(4 + surface.vertices.size() * 28);
    uint32_t vertexCount = (uint32_t)surface.vertices.size();
    memcpy(vertexBytes.data(), &vertexCount, 4);
    boxMin = {1e30f, 1e30f, 1e30f};
    boxMax = {-1e30f, -1e30f, -1e30f};
    for (size_t vertexIndex = 0; vertexIndex < surface.vertices.size(); vertexIndex++) {
        uint8_t* dest = &vertexBytes[4 + vertexIndex * 28];
        const ImpVert& vertex = surface.vertices[vertexIndex];
        memcpy(dest, vertex.position, 12);
        if (!fmt.bytes) {
            float packed[3] = {pack_dir(vertex.normal), pack_dir(&tangents[vertexIndex].x),
                               pack_dir(&bitangents[vertexIndex].x)};
            memcpy(dest + 12, packed, 12);
        } else
            for (int vectorIndex = 0; vectorIndex < 3; vectorIndex++) {
                const float* direction = vectorIndex == 0   ? vertex.normal
                                         : vectorIndex == 1 ? &tangents[vertexIndex].x
                                                            : &bitangents[vertexIndex].x;
                uint8_t* bytes = dest + 12 + 4 * vectorIndex;
                for (int axis = 0; axis < 3; axis++)
                    bytes[2 - axis] = (uint8_t)std::clamp((int)lroundf((direction[axis] + 1) * 127.5f), 0, 255);
                bytes[3] = fmt.fourth[vectorIndex];
            }
        uint16_t halfUv[2] = {PackedVector::XMConvertFloatToHalf(vertex.uv[0]),
                              PackedVector::XMConvertFloatToHalf(vertex.uv[1])};
        memcpy(dest + 24, halfUv, 4);
        for (int axis = 0; axis < 3; axis++) {
            (&boxMin.x)[axis] = std::min((&boxMin.x)[axis], vertex.position[axis]);
            (&boxMax.x)[axis] = std::max((&boxMax.x)[axis], vertex.position[axis]);
        }
    }

    // Indices: 16 bits each.
    std::vector<uint8_t> indexBytes(4 + surface.indices.size() * 2);
    uint32_t indexCount = (uint32_t)surface.indices.size();
    memcpy(indexBytes.data(), &indexCount, 4);
    for (size_t indexAt = 0; indexAt < surface.indices.size(); indexAt++) {
        uint16_t index16 = (uint16_t)surface.indices[indexAt];
        memcpy(&indexBytes[4 + indexAt * 2], &index16, 2);
    }

    // Bounds: the box, then per axis direction the projected area divided by the box face's area.
    float proj[6] = {0, 0, 0, 0, 0, 0};  // projected area per axis direction (+x -x +y -y +z -z)
    for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3) {
        const float* pointA = surface.vertices[surface.indices[tri]].position;
        const float* pointB = surface.vertices[surface.indices[tri + 1]].position;
        const float* pointC = surface.vertices[surface.indices[tri + 2]].position;
        float edgeU[3] = {pointB[0] - pointA[0], pointB[1] - pointA[1], pointB[2] - pointA[2]};
        float edgeW[3] = {pointC[0] - pointA[0], pointC[1] - pointA[1], pointC[2] - pointA[2]};
        float cross[3] = {edgeU[1] * edgeW[2] - edgeU[2] * edgeW[1], edgeU[2] * edgeW[0] - edgeU[0] * edgeW[2],
                          edgeU[0] * edgeW[1] - edgeU[1] * edgeW[0]};
        for (int axis = 0; axis < 3; axis++)
            proj[2 * axis + (cross[axis] > 0 ? 0 : 1)] += fabsf(cross[axis]) / 2;
    }
    float extent[3] = {boxMax.x - boxMin.x, boxMax.y - boxMin.y, boxMax.z - boxMin.z};
    float face[3] = {extent[1] * extent[2], extent[0] * extent[2], extent[0] * extent[1]};
    float bounds[18] = {boxMin.x, boxMin.y, boxMin.z, boxMax.x, boxMax.y, boxMax.z};
    for (int direction = 0; direction < 6; direction++) {
        bounds[6 + direction] = face[direction / 2] > 1e-6f ? proj[direction] / face[direction / 2] : 0;
        bounds[12 + direction] = 1;
    }

    float density = 10.f;
    std::vector<uint8_t> out;
    chunk(out, 3, vertexBytes.data(), vertexBytes.size());
    chunk(out, 4, indexBytes.data(), indexBytes.size());
    chunk(out, fmt.densityChunk, &density, 4);
    chunk(out, fmt.boundsChunk, bounds, sizeof bounds);
    return out;
}
// Splits surfaces with more than 65535 vertices into parts (the game's indices are 16 bits).
static void imp_split(std::vector<ImpSurf>& surf) {
    std::vector<ImpSurf> out;
    for (auto& surface : surf) {
        if (surface.vertices.size() <= 65535) {
            out.push_back(std::move(surface));
            continue;
        }
        size_t tri = 0;
        int part = 0;
        std::vector<ImpVert> verts;
        std::vector<uint32_t> idx;
        verts.swap(surface.vertices);
        idx.swap(surface.indices);  // the parts copy the surface without its geometry
        while (tri < idx.size()) {
            // Fill one part with triangles until it holds 65535 vertices.
            ImpSurf piece = surface;
            piece.name = surface.name + (part ? "_" + std::to_string(part + 1) : "");
            part++;
            std::unordered_map<uint32_t, uint32_t> remap;
            for (; tri + 2 < idx.size() && piece.vertices.size() + 3 <= 65535; tri += 3)
                for (int corner = 0; corner < 3; corner++) {
                    uint32_t vertexIndex = idx[tri + corner];
                    auto it = remap.find(vertexIndex);
                    if (it == remap.end()) {
                        it = remap.emplace(vertexIndex, (uint32_t)piece.vertices.size()).first;
                        piece.vertices.push_back(verts[vertexIndex]);
                    }
                    piece.indices.push_back(it->second);
                }
            if (tri + 2 >= idx.size())
                tri = idx.size();
            out.push_back(std::move(piece));
        }
    }
    surf.swap(out);
}
// Makes a name safe for game paths: lower case, letters, digits and '_' only, at most 40 characters.
std::string imp_safe(std::string text) {
    for (auto& letter : text) {
        letter = (char)tolower((unsigned char)letter);
        if (!(isalnum((unsigned char)letter) || letter == '_'))
            letter = '_';
    }
    while (!text.empty() && text[0] == '_')
        text.erase(0, 1);
    return text.empty() ? "surface" : text.substr(0, 40);
}

static void imp_transform(std::vector<ImpSurf>& surfaces, const ImpOptions& opt) {
    for (auto& surface : surfaces) {
        for (auto& vertex : surface.vertices) {
            if (opt.zUp) {
                float newY = vertex.position[2];
                float newZ = -vertex.position[1];
                vertex.position[1] = newY;
                vertex.position[2] = newZ;
                newY = vertex.normal[2];
                newZ = -vertex.normal[1];
                vertex.normal[1] = newY;
                vertex.normal[2] = newZ;
            }
            for (int axis = 0; axis < 3; axis++)
                vertex.position[axis] *= opt.scale;
        }
        if (opt.flipWinding)
            for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3)
                std::swap(surface.indices[tri + 1], surface.indices[tri + 2]);
    }
    imp_split(surfaces);
}

static void imp_unique_names(std::vector<ImpSurf>& surfaces) {
    std::set<std::string> used;
    for (auto& surface : surfaces) {
        std::string baseName = imp_safe(surface.name);
        int suffix = 1;
        std::string candidate = baseName;
        while (used.count(candidate))
            candidate = baseName + "_" + std::to_string(++suffix);
        used.insert(candidate);
        surface.name = candidate;
    }
}

struct ImpTemplate {
    bc::Node modelSettings;
    bc::Node renderProps;
    bc::Node surfaceProps;
    bc::Node material;
    ImpFormat fmt;
};

// Returns what is missing, empty when all is there.
static std::string imp_load_template(const Vfs& vfs, ImpTemplate& tpl) {
    std::string templateBase = std::string("models/") + kImpTemplateModel + ".model/";
    std::vector<uint8_t> bytes;
    try {
        if (!vfs.read(templateBase + "settings", bytes, false))
            return "the game has no " + templateBase + "settings to start from";
        tpl.modelSettings = bc::load(bytes);
        if (!vfs.read(templateBase + "render/export_properties", bytes, false))
            return "template export_properties missing";
        tpl.renderProps = bc::load(bytes);
        std::string templateSurface;
        if (bc::Node* lodList = tpl.modelSettings.get("lod_hierrarchy.LOD0.surfaces"))
            if (!lodList->kids.empty())
                templateSurface = lodList->kids[0].text();
        if (!vfs.read(templateBase + "render/" + templateSurface + "/export_properties", bytes, false))
            return "template surface export_properties missing";
        tpl.surfaceProps = bc::load(bytes);
        if (vfs.read(templateBase + "render/" + templateSurface + "/converted_model", bytes, false))
            tpl.fmt = imp_format(bytes);
        if (!vfs.read(std::string("material_instances/") + kImpTemplateMaterial + ".material", bytes, false))
            return "template material missing";
        tpl.material = bc::load(bytes);
    } catch (...) {
        return "cannot read the template model / material";
    }
    return "";
}

// The emptied lists; one entry of each is kept as the pattern for new ones.
struct ImpLists {
    bc::Node* materialSettings = nullptr;
    bc::Node materialTemplate;
    bc::Node* lod0 = nullptr;
    bc::Node lodEntryTemplate;
};

static ImpLists imp_clear_lists(bc::Node& modelSettings) {
    ImpLists lists;
    lists.materialSettings = modelSettings.child("material_settings");
    lists.materialTemplate =
        lists.materialSettings && !lists.materialSettings->kids.empty() ? lists.materialSettings->kids[0] : bc::Node{};
    if (lists.materialSettings)
        lists.materialSettings->kids.clear();
    if (bc::Node* materialSettings1 = modelSettings.child("material_settings_1"))
        materialSettings1->kids.clear();
    lists.lod0 = modelSettings.get("lod_hierrarchy.LOD0.surfaces");
    lists.lodEntryTemplate = lists.lod0 && !lists.lod0->kids.empty() ? lists.lod0->kids[0] : bc::Node{};
    if (lists.lod0)
        lists.lod0->kids.clear();
    for (const char* path : {"lod_hierrarchy.LOD1.surfaces", "lod_hierrarchy.LOD2.surfaces"})
        if (bc::Node* lodList = modelSettings.get(path))
            lodList->kids.clear();
    // The template's LOD2 is an empty list: give it LOD1's shape, emptied above.
    if (bc::Node* lod1 = modelSettings.get("lod_hierrarchy.LOD1"))
        if (bc::Node* lod2 = modelSettings.get("lod_hierrarchy.LOD2"))
            if (!lod2->child("surfaces") && lod1->child("surfaces")) {
                *lod2 = *lod1;
                lod2->name = "LOD2";
            }
    return lists;
}

struct ImpTotals {
    XMFLOAT3 bmin{1e30f, 1e30f, 1e30f};
    XMFLOAT3 bmax{-1e30f, -1e30f, -1e30f};
    size_t tris = 0;
    size_t verts = 0;
    int textures = 0;
};

// False when the overlay is not writable.
static bool imp_surface_geometry(const Settings& settings, const std::string& base, const ImpSurf& surface,
                                 const ImpTemplate& tpl, const std::string& matPath, ImpTotals& totals) {
    XMFLOAT3 surfaceMin;
    XMFLOAT3 surfaceMax;
    std::vector<uint8_t> convertedModel = imp_converted_model(surface, surfaceMin, surfaceMax, tpl.fmt);
    if (!overlay_write(settings, base + "render/" + surface.name + "/converted_model", convertedModel))
        return false;
    for (int axis = 0; axis < 3; axis++) {
        (&totals.bmin.x)[axis] = std::min((&totals.bmin.x)[axis], (&surfaceMin.x)[axis]);
        (&totals.bmax.x)[axis] = std::max((&totals.bmax.x)[axis], (&surfaceMax.x)[axis]);
    }
    totals.tris += surface.indices.size() / 3;
    totals.verts += surface.vertices.size();
    bc::Node props = tpl.surfaceProps;
    float center[3] = {(surfaceMin.x + surfaceMax.x) / 2, (surfaceMin.y + surfaceMax.y) / 2,
                       (surfaceMin.z + surfaceMax.z) / 2};
    set_vec3(props.child("bounding_box"), "min", &surfaceMin.x);
    set_vec3(props.child("bounding_box"), "max", &surfaceMax.x);
    set_vec3(props.child("bounding_sphere"), "center", center);
    if (bc::Node* radius = props.get("bounding_sphere.radius"))
        radius->set_float(sqrtf((surfaceMax.x - surfaceMin.x) * (surfaceMax.x - surfaceMin.x) +
                                (surfaceMax.y - surfaceMin.y) * (surfaceMax.y - surfaceMin.y) +
                                (surfaceMax.z - surfaceMin.z) * (surfaceMax.z - surfaceMin.z)) /
                          2);
    if (bc::Node* source = props.child("source")) {
        if (bc::Node* field = source->child("mesh_name"))
            field->set_text(surface.name);
        if (bc::Node* field = source->child("texture_name"))
            field->set_text(matPath + "_albedo");
        if (bc::Node* field = source->child("indices"))
            field->val = (uint32_t)surface.indices.size();
        if (bc::Node* field = source->child("primitives"))
            field->val = (uint32_t)(surface.indices.size() / 3);
        if (bc::Node* field = source->child("vertices"))
            field->val = (uint32_t)surface.vertices.size();
    }
    overlay_write(settings, base + "render/" + surface.name + "/export_properties", bc::dump(props));
    return true;
}

struct ImpTextures {
    bool hasAlbedo = false;
    bool hasNormal = false;
    bool hasSmoothness = false;
    bool hasMetalness = false;
    bool cut = false;
};

static ImpTextures imp_surface_textures(const Editor& editor, const ImpScene& scene, const ImpSurf& surface,
                                        const ImpOptions& opt, const std::string& tex, ImpTotals& totals,
                                        std::string& report) {
    ImpTextures written;
    written.cut = surface.alphaTest;
    Img image;
    if (img_load(scene, surface.albedo, image, opt.maxTexture)) {
        written.hasAlbedo = true;
        written.cut = surface.alphaAuto ? image.alpha && img_cutout(image) : written.cut && image.alpha;
        imp_texture(editor.settings, editor.vfs, tex + "_albedo", image, 0);
        totals.textures++;
    } else if (!surface.albedo.empty())
        report += "  texture not readable: " + surface.albedo + "\n";
    // Normal map as DXT5nm: x in alpha, y in green.
    if (img_load(scene, surface.normal, image, opt.maxTexture)) {
        for (size_t pixel = 0; pixel < image.pixels.size(); pixel += 4) {
            uint8_t normalX = image.pixels[pixel + 2];
            uint8_t normalY = image.pixels[pixel + 1];
            if (opt.flipGreen)
                normalY = (uint8_t)(255 - normalY);
            image.pixels[pixel] = 0;
            image.pixels[pixel + 1] = normalY;
            image.pixels[pixel + 2] = 0;
            image.pixels[pixel + 3] = normalX;
        }
        written.hasNormal = true;
        imp_texture(editor.settings, editor.vfs, tex + "_normal", image, 1);
        totals.textures++;
    }
    // Smoothness: grey, from the chosen channel (roughness is inverted).
    if (img_load(scene, surface.rough, image, opt.maxTexture)) {
        for (size_t pixel = 0; pixel < image.pixels.size(); pixel += 4) {
            uint8_t rough = image.pixels[pixel + surface.roughCh];
            uint8_t smooth = surface.roughIsSmooth ? rough : (uint8_t)(255 - rough);
            image.pixels[pixel] = image.pixels[pixel + 1] = image.pixels[pixel + 2] = smooth;
            image.pixels[pixel + 3] = 255;
        }
        written.hasSmoothness = true;
        imp_texture(editor.settings, editor.vfs, tex + "_smoothness", image, 2);
        totals.textures++;
    }
    // Metalness: grey, from the chosen channel.
    if (!surface.metal.empty() && img_load(scene, surface.metal, image, opt.maxTexture)) {
        for (size_t pixel = 0; pixel < image.pixels.size(); pixel += 4) {
            uint8_t metal = image.pixels[pixel + surface.metalCh];
            image.pixels[pixel] = image.pixels[pixel + 1] = image.pixels[pixel + 2] = metal;
            image.pixels[pixel + 3] = 255;
        }
        written.hasMetalness = true;
        imp_texture(editor.settings, editor.vfs, tex + "_metalness", image, 2);
        totals.textures++;
    }
    return written;
}

static void imp_effect_params(bc::Node* effect, const ImpSurf& surface, const std::string& tex,
                              const ImpTextures& written) {
    // 0.69 keys, then 0.47's (a key the template lacks is simply not set).
    set_param(effect, "t_albedo", written.hasAlbedo ? tex + "_albedo" : "");
    set_param(effect, "use_t_albedo", written.hasAlbedo);
    set_param(effect, "texture_diffuse", written.hasAlbedo ? tex + "_albedo" : "");
    set_param(effect, "use_tdiffuse", written.hasAlbedo);
    set_param(effect, "t_normal", written.hasNormal ? tex + "_normal" : "");
    set_param(effect, "use_t_normal", written.hasNormal);
    set_param(effect, "texture_normal", written.hasNormal ? tex + "_normal" : "");
    set_param(effect, "use_nmap", written.hasNormal);
    for (const char* key : {"t_normal_detail", "texture_vertex_blended_normal", "texture_alphablended_normal"})
        set_param(effect, key, written.hasNormal ? tex + "_normal" : "");
    set_param(effect, "t_smoothness", written.hasSmoothness ? tex + "_smoothness" : "");
    set_param(effect, "use_t_smoothness", written.hasSmoothness);
    set_param(effect, "texture_specular_intensity", written.hasSmoothness ? tex + "_smoothness" : "");
    set_param(effect, "t_metalness", written.hasMetalness ? tex + "_metalness" : "");
    set_param(effect, "use_t_metalness", written.hasMetalness);
    set_param(effect, "use_alpha_test", written.cut);
    if (written.cut)
        set_param_float(effect, "alpha_ref", 0.5f);
    for (const char* key : {"albedo_color", "constant_diffuse"})
        if (bc::Node* entry = effect->child(key))
            if (bc::Node* valueNode = entry->child("value"))
                if (valueNode->vec() && valueNode->float_count() >= 3)
                    memcpy(valueNode->floats(), surface.color, 4 * std::min(valueNode->float_count(), 4));
    set_param(effect, "two_sided", surface.twoSided);
    if (!surface.detailAlbedo.empty()) {
        set_param(effect, "t_albedo_detail", surface.detailAlbedo);
        set_param(effect, "use_t_albedo_detail", true);
        set_param_float(effect, "detail_albedo_tile_factor", surface.detailTile);
        set_param_float(effect, "detail_albedo_lerp_factor", surface.detailLerp);
    }
    if (!surface.detailNormal.empty()) {
        set_param(effect, "t_normal_detail", surface.detailNormal);
        set_param(effect, "use_t_normal_detail", true);
        set_param_float(effect, "tile_detail_normal", surface.detailNormalTile);
        set_param_float(effect, "scale_detail_normal", surface.detailNormalScale);
    }
}

// Also records it as cutout and in the scene's pool.
static void imp_surface_material(Editor& editor, const ImpSurf& surface, const ImpOptions& opt,
                                 const bc::Node& templateMaterial, const std::string& matPath,
                                 const ImpTextures& written) {
    bc::Node material = templateMaterial;
    bc::Node* stage = material.get("material.g_stage");
    bc::Node* effect = stage ? stage->child("effect") : nullptr;
    if (effect)
        imp_effect_params(effect, surface, matPath, written);
    set_param(stage, "two_sided", surface.twoSided);
    overlay_write(editor.settings, "material_instances/" + matPath + ".material", bc::dump(material));
    if (written.cut)
        editor.cutoutMaterials.insert(matPath);
    else
        editor.cutoutMaterials.erase(matPath);
    if (opt.materialPool && !surface.materialKey.empty())
        (*opt.materialPool)[surface.materialKey] = matPath;
}

static void imp_list_surface(bc::Node& modelSettings, ImpLists& lists, const ImpSurf& surface,
                             const std::string& matPath) {
    if (lists.materialSettings) {
        bc::Node entry = lists.materialTemplate;
        entry.name = surface.name;
        if (bc::Node* materialName = entry.child("material_name"))
            materialName->set_text(matPath);
        lists.materialSettings->kids.push_back(entry);
    }
    bc::Node* lodList = surface.lod == 0 ? lists.lod0
                                         : modelSettings.get(surface.lod == 1 ? "lod_hierrarchy.LOD1.surfaces"
                                                                              : "lod_hierrarchy.LOD2.surfaces");
    if (lodList) {
        bc::Node entry = lists.lodEntryTemplate;
        entry.set_text(surface.name);
        lodList->kids.push_back(entry);
    }
}

// Own textures and material unless reused; false when the overlay is not writable.
static bool imp_write_surface(Editor& editor, const ImpScene& scene, ImpSurf& surface, const ImpOptions& opt,
                              const std::string& base, const std::string& tname, ImpTemplate& tpl, ImpLists& lists,
                              ImpTotals& totals, std::string& report) {
    // A material the scene already wrote is only referenced: its textures exist once.
    bool reuse = opt.materialPool && !surface.materialKey.empty() && opt.materialPool->count(surface.materialKey);
    std::string matPath = reuse ? (*opt.materialPool)[surface.materialKey] : tname + "/" + surface.name;
    bool gameMaterial = surface.name.rfind("game_", 0) == 0 &&
                        editor.vfs.exists("material_instances/" + imp_game_material(surface.name) + ".material");
    // E.g. the game's own water: nothing written.
    if (gameMaterial) {
        reuse = true;
        matPath = imp_game_material(surface.name);
    }
    if (!imp_surface_geometry(editor.settings, base, surface, tpl, matPath, totals))
        return false;
    bool layered = !surface.layers.empty();
    if (layered && !reuse) {
        std::string problem = imp_layered_material(editor.settings, editor.vfs, matPath, surface);
        if (!problem.empty())
            report += "  " + problem + "\n";
        totals.textures++;
    }
    if (!reuse && !layered) {
        ImpTextures written = imp_surface_textures(editor, scene, surface, opt, matPath, totals, report);
        imp_surface_material(editor, surface, opt, tpl.material, matPath, written);
    }
    surface.alphaTest = editor.cutoutMaterials.count(matPath) > 0;  // the collision below leaves cutouts out when asked
    imp_list_surface(tpl.modelSettings, lists, surface, matPath);
    return true;
}

// The collision mesh: welded vertices, triangles, and per triangle its surface type (an index into types).
struct ImpCollision {
    std::vector<float> verts;
    std::vector<uint32_t> indices;
    std::vector<uint16_t> faces;
    std::vector<std::pair<std::string, int>> types;
};

static void imp_collision_mesh(const ImpScene& scene, const ImpOptions& opt, ImpCollision& collision) {
    std::map<std::array<float, 3>, uint32_t> weld;
    // shortcut: collision from the coarsest detail level (a map's merged collision from LOD0 ran out of memory);
    // a dedicated collision mesh (Unreal's simple collision) would fit walls better
    int collisionLod = 0;
    for (auto& surface : scene.surf)
        collisionLod = std::max(collisionLod, surface.lod);
    for (auto& surface : scene.surf)
        if (surface.lod == collisionLod && !(opt.collisionSkipAlpha && surface.alphaTest) &&
            surface.name.rfind("game_water__", 0) != 0) {  // water: swum, not walked on
            // The surface type: its own, else the option's or a guess from the names.
            std::pair<std::string, int> type{opt.gameMaterial, opt.gameMaterialId};
            if (!surface.gameMaterial.empty())
                type = {surface.gameMaterial, surface.gameMaterialId};
            else if (opt.autoSurface)
                imp_surface_guess(surface.name + " " + surface.materialKey + " " + surface.albedo, type.first,
                                  type.second);
            size_t typeIndex =
                std::find(collision.types.begin(), collision.types.end(), type) - collision.types.begin();
            if (typeIndex == collision.types.size())
                collision.types.push_back(type);
            // Weld corners at the same position; drop triangles that collapse.
            for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3) {
                uint32_t triangle[3];
                for (int corner = 0; corner < 3; corner++) {
                    const float* point = surface.vertices[surface.indices[tri + corner]].position;
                    std::array<float, 3> key{point[0], point[1], point[2]};
                    auto it = weld.find(key);
                    if (it == weld.end()) {
                        it = weld.emplace(key, (uint32_t)(collision.verts.size() / 3)).first;
                        collision.verts.insert(collision.verts.end(), point, point + 3);
                    }
                    triangle[corner] = it->second;
                }
                if (triangle[0] != triangle[1] && triangle[1] != triangle[2] && triangle[0] != triangle[2]) {
                    collision.indices.insert(collision.indices.end(), triangle, triangle + 3);
                    collision.faces.push_back((uint16_t)typeIndex);
                }
            }
        }
}

static void imp_collision_settings(bc::Node& modelSettings, const ImpCollision& collision, bool collide) {
    if (bc::Node* gameMaterials = modelSettings.child("game_material_settings")) {
        bc::Node entryTemplate = !gameMaterials->kids.empty() ? gameMaterials->kids.back() : bc::Node{};
        gameMaterials->kids.clear();
        if (collide)
            for (auto& type : collision.types) {
                bc::Node entry = entryTemplate;
                entry.name = "coll_" + type.first;
                if (bc::Node* field = entry.child("game_material_name"))
                    field->set_text(type.first);
                if (bc::Node* field = entry.child("game_material_id"))
                    field->val = (uint32_t)type.second;
                gameMaterials->kids.push_back(entry);
            }
    }
    if (bc::Node* field = modelSettings.child("collision_enabled"))
        field->val = collide;
    if (bc::Node* field = modelSettings.child("walker_collision_enabled"))
        field->val = collide;
}

static void imp_collision_files(const Settings& settings, const std::string& base, const ImpCollision& collision,
                                std::string& report) {
    std::vector<uint8_t> vertexChunk;
    std::vector<uint8_t> indexChunk;
    std::vector<uint8_t> faceChunk;
    chunk(vertexChunk, 25, collision.verts.data(), collision.verts.size() * 4);
    chunk(indexChunk, 26, collision.indices.data(), collision.indices.size() * 4);
    // u16 count, then the entries' names.
    std::vector<uint8_t> names = {(uint8_t)(collision.types.size() & 255), (uint8_t)(collision.types.size() >> 8)};
    for (auto& type : collision.types) {
        std::string entry = "coll_" + type.first;
        names.insert(names.end(), entry.begin(), entry.end());
        names.push_back(0);
    }
    chunk(faceChunk, 27, names.data(), names.size());
    chunk(faceChunk, 28, collision.faces.data(), collision.faces.size() * 2);
    for (const char* dir : {"collision/", "walker_collision/"}) {
        overlay_write(settings, base + dir + "vertices", vertexChunk);
        overlay_write(settings, base + dir + "indices", indexChunk);
        overlay_write(settings, base + dir + "face_data", faceChunk);
    }
    std::string list;
    for (auto& type : collision.types)
        list += (list.empty() ? "" : ", ") + type.first;
    report +=
        "  collision: " + std::to_string(collision.indices.size() / 3) + " triangles, surface types " + list + "\n";
}

// So a re-import shows the new files.
static void imp_forget_cached(Renderer& renderer, const std::string& name, const std::string& tname) {
    renderer.models.erase(name);
    for (auto it = renderer.materials.begin(); it != renderer.materials.end();)
        it = it->first.rfind(tname + "/", 0) == 0 ? renderer.materials.erase(it) : std::next(it);
    for (auto it = renderer.textures.begin(); it != renderer.textures.end();)
        it = it->first.rfind(tname + "/", 0) == 0 ? renderer.textures.erase(it) : std::next(it);
}

// name like "import/crate_01"; ok tells whether the model was written.
std::string imp_write(Editor& editor, Renderer& renderer, ImpScene& scene, const std::string& name,
                      const ImpOptions& opt, bool& ok) {
    ok = false;
    std::string report;
    scene.surf.erase(
        std::remove_if(scene.surf.begin(), scene.surf.end(),
                       [](const ImpSurf& surface) { return surface.indices.size() < 3 || surface.vertices.empty(); }),
        scene.surf.end());
    if (scene.surf.empty())
        return "nothing to import: " + (scene.err.empty() ? std::string("no triangles found") : scene.err);
    imp_transform(scene.surf, opt);
    imp_unique_names(scene.surf);
    std::string base = "models/" + name + ".model/";
    ImpTemplate tpl;
    std::string problem = imp_load_template(editor.vfs, tpl);
    if (!problem.empty())
        return problem;
    ImpTotals totals;
    ImpLists lists = imp_clear_lists(tpl.modelSettings);
    std::string tname = name;
    for (auto& letter : tname)
        if (letter == '\\')
            letter = '/';
    for (auto& surface : scene.surf)
        if (!imp_write_surface(editor, scene, surface, opt, base, tname, tpl, lists, totals, report))
            return "cannot write into the overlay folder";
    set_vec3(tpl.renderProps.child("bounding_box"), "min", &totals.bmin.x);
    set_vec3(tpl.renderProps.child("bounding_box"), "max", &totals.bmax.x);
    if (bc::Node* field = tpl.renderProps.child("src_filename"))
        field->set_text("imported");
    overlay_write(editor.settings, base + "render/export_properties", bc::dump(tpl.renderProps));
    // Collision: none when nothing solid is left.
    ImpCollision collision;
    if (opt.collision)
        imp_collision_mesh(scene, opt, collision);
    bool collide = opt.collision && !collision.indices.empty();
    imp_collision_settings(tpl.modelSettings, collision, collide);
    if (opt.collision && !collide)
        report += "  collision: none (no solid surface left)\n";
    if (collide)
        imp_collision_files(editor.settings, base, collision, report);
    for (int level = 0; level < 3; level++)
        if (opt.lodSwitch[level] >= 0)
            if (bc::Node* field = tpl.modelSettings.get("lod_switching.param" + std::to_string(level)))
                field->set_float(opt.lodSwitch[level]);
    overlay_write(editor.settings, base + "settings", bc::dump(tpl.modelSettings));
    imp_forget_cached(renderer, name, tname);
    char head[400];
    snprintf(head, sizeof head,
             "model %s: %d surfaces, %d triangles, %d vertices, %d textures; size %.2f x %.2f x %.2f m\n", name.c_str(),
             (int)scene.surf.size(), (int)totals.tris, (int)totals.verts, totals.textures,
             totals.bmax.x - totals.bmin.x, totals.bmax.y - totals.bmin.y, totals.bmax.z - totals.bmin.z);
    ok = true;
    return head + report + (scene.note.empty() ? "" : "  " + scene.note + "\n");
}
