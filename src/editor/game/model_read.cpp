// Readers fill an ImpScene in the source convention (right handed, y up, counter-clockwise front, uv origin top
// left); imp_to_engine() then mirrors z and reverses the winding.
// Not read: skinning / animation (imported as the bind pose), Draco / meshopt compressed glTF, ASCII FBX, cameras,
// lights.
#include "game/model_read.h"
#include "game/imported_model.h"
#include "game/model_write.h"
#include "project/project.h"
#include "render/materials.h"
#include "render/models.h"
#include "render/scene.h"
#include "render/textures.h"
#include "tools/scene_import.h"

bool file_bytes(const fs::path& path, std::vector<uint8_t>& bytes) {
    FILE* file = _wfopen(path.c_str(), L"rb");
    if (!file)
        return false;
    _fseeki64(file, 0, SEEK_END);
    bytes.resize((size_t)_ftelli64(file));
    _fseeki64(file, 0, SEEK_SET);
    bytes.resize(fread(bytes.data(), 1, bytes.size(), file));
    fclose(file);
    return true;
}
// The model may have been made on another PC: tries the path as given, then the file name in the model's folder
// and the usual texture folders. "" when not found.
static std::string imp_find_texture(const fs::path& dir, std::string ref) {
    if (ref.empty())
        return "";
    for (auto& letter : ref)
        if (letter == '\\')
            letter = '/';
    std::error_code ec;
    fs::path refPath = fs::u8path(ref);
    fs::path name = refPath.filename();
    for (const fs::path& candidate :
         {refPath.is_absolute() ? refPath : dir / refPath, dir / name, dir / "textures" / name, dir / "Textures" / name,
          dir / "tex" / name, dir.parent_path() / "textures" / name})
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec))
            return candidate.u8string();
    return "";
}
// Welds identical corners into one vertex.
struct ImpBuilder {
    ImpSurf* surface;
    std::unordered_map<std::string, uint32_t> seen;
    explicit ImpBuilder(ImpSurf* target) : surface(target) {
    }
    void corner(const ImpVert& vertex) {
        std::string key((const char*)&vertex, sizeof vertex);
        auto it = seen.find(key);
        if (it == seen.end()) {
            it = seen.emplace(key, (uint32_t)surface->vertices.size()).first;
            surface->vertices.push_back(vertex);
        }
        surface->indices.push_back(it->second);
    }
};
// Smooth normals, averaged over all corners at the same position.
static void imp_normals(ImpSurf& surface) {
    // Sum each triangle's face normal (its length is twice the area, so big triangles weigh more) per position.
    std::map<std::array<float, 3>, std::array<float, 3>> acc;
    for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3) {
        const float* pointA = surface.vertices[surface.indices[tri]].position;
        const float* pointB = surface.vertices[surface.indices[tri + 1]].position;
        const float* pointC = surface.vertices[surface.indices[tri + 2]].position;
        float edgeU[3] = {pointB[0] - pointA[0], pointB[1] - pointA[1], pointB[2] - pointA[2]};
        float edgeW[3] = {pointC[0] - pointA[0], pointC[1] - pointA[1], pointC[2] - pointA[2]};
        float normal[3] = {edgeU[1] * edgeW[2] - edgeU[2] * edgeW[1], edgeU[2] * edgeW[0] - edgeU[0] * edgeW[2],
                           edgeU[0] * edgeW[1] - edgeU[1] * edgeW[0]};
        for (int corner = 0; corner < 3; corner++) {
            const float* point = surface.vertices[surface.indices[tri + corner]].position;
            auto& sum = acc[{point[0], point[1], point[2]}];
            for (int axis = 0; axis < 3; axis++)
                sum[axis] += normal[axis];
        }
    }
    // Each vertex gets its position's sum, normalised (straight up if the sum is zero).
    for (auto& vertex : surface.vertices) {
        auto& sum = acc[{vertex.position[0], vertex.position[1], vertex.position[2]}];
        float length = sqrtf(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        for (int axis = 0; axis < 3; axis++)
            vertex.normal[axis] = length > 1e-20f ? sum[axis] / length : (axis == 1 ? 1.f : 0.f);
    }
}
// Mirrors z (the other handedness); the picture stays the same, so the winding has to turn.
void imp_to_engine(ImpScene& scene) {
    for (auto& surface : scene.surf) {
        for (auto& vertex : surface.vertices) {
            vertex.position[2] = -vertex.position[2];
            vertex.normal[2] = -vertex.normal[2];
        }
        for (size_t tri = 0; tri + 2 < surface.indices.size(); tri += 3)
            std::swap(surface.indices[tri + 1], surface.indices[tri + 2]);
    }
}

// The builder of a surface, made on its first use and pointed at the surface (the list may have moved it).
static ImpBuilder& imp_builder(std::vector<std::unique_ptr<ImpBuilder>>& builders, std::vector<ImpSurf>& surfaces,
                               size_t surfaceIndex) {
    while (builders.size() <= surfaceIndex)
        builders.push_back(nullptr);
    if (!builders[surfaceIndex])
        builders[surfaceIndex] = std::make_unique<ImpBuilder>(nullptr);
    builders[surfaceIndex]->surface = &surfaces[surfaceIndex];
    return *builders[surfaceIndex];
}

// kd: colour texture; pr / pm: roughness / metalness textures.
struct ObjMtl {
    std::string kd, bump, pr, pm;
    float color[4] = {1, 1, 1, 1};
};

// Drops a map statement's options ("-bm 1", "-o u v w", ...), leaving the file name.
static std::string obj_option_rest(std::istringstream& lineStream) {
    std::string result;
    std::string word;
    while (lineStream >> word) {
        if (word[0] == '-' && word.size() > 1 && isalpha((unsigned char)word[1])) {
            std::string skip;
            lineStream >> skip;
            if (word == "-o" || word == "-s" || word == "-t") {
                lineStream >> skip;
                lineStream >> skip;
            }
            continue;
        }
        result += (result.empty() ? "" : " ") + word;
    }
    return result;
}

static void obj_load_mtl(const fs::path& dir, const std::string& name, std::map<std::string, ObjMtl>& mtls) {
    std::vector<uint8_t> mtlBytes;
    if (!file_bytes(dir / fs::u8path(name), mtlBytes))
        return;
    std::istringstream in(std::string(mtlBytes.begin(), mtlBytes.end()));
    std::string line;
    std::string current;
    while (std::getline(in, line)) {
        std::istringstream lineStream(line);
        std::string keyword;
        lineStream >> keyword;
        for (auto& letter : keyword)
            letter = (char)tolower((unsigned char)letter);
        if (keyword == "newmtl") {
            lineStream >> current;
            mtls[current];
        } else if (current.empty())
            continue;
        else if (keyword == "map_kd")
            mtls[current].kd = imp_find_texture(dir, obj_option_rest(lineStream));
        else if (keyword == "map_bump" || keyword == "bump" || keyword == "norm" || keyword == "map_kn")
            mtls[current].bump = imp_find_texture(dir, obj_option_rest(lineStream));
        else if (keyword == "map_pr")
            mtls[current].pr = imp_find_texture(dir, obj_option_rest(lineStream));
        else if (keyword == "map_pm")
            mtls[current].pm = imp_find_texture(dir, obj_option_rest(lineStream));
        else if (keyword == "kd")
            lineStream >> mtls[current].color[0] >> mtls[current].color[1] >> mtls[current].color[2];
        else if (keyword == "d")
            lineStream >> mtls[current].color[3];
    }
}

struct ObjState {
    std::vector<float> positions;
    std::vector<float> uvs;
    std::vector<float> normals;
    std::map<std::string, size_t> surfOf;
    std::vector<std::unique_ptr<ImpBuilder>> builders;
    std::string mat = "default";
    bool anyN = true;
};

// "v", "v/vt", "v//vn" or "v/vt/vn"; numbers count from 1, negative ones from the end. False when its position
// does not exist.
static bool obj_corner(const std::string& word, ObjState& state, ImpVert& vertex) {
    int vi = 0;
    int ti = 0;
    int ni = 0;
    const char* cornerText = word.c_str();
    vi = atoi(cornerText);
    const char* slash1 = strchr(cornerText, '/');
    if (slash1) {
        if (slash1[1] != '/')
            ti = atoi(slash1 + 1);
        const char* slash2 = strchr(slash1 + 1, '/');
        if (slash2)
            ni = atoi(slash2 + 1);
    }
    auto fix = [](int index, size_t count) {
        return index < 0 ? (int)count + index : index - 1;
    };
    int vertexAt = fix(vi, state.positions.size() / 3);
    int uvAt = ti ? fix(ti, state.uvs.size() / 2) : -1;
    int normalAt = ni ? fix(ni, state.normals.size() / 3) : -1;
    vertex = ImpVert{};
    if (vertexAt < 0 || (size_t)vertexAt * 3 + 2 >= state.positions.size())
        return false;
    memcpy(vertex.position, &state.positions[(size_t)vertexAt * 3], 12);
    if (uvAt >= 0 && (size_t)uvAt * 2 + 1 < state.uvs.size())
        memcpy(vertex.uv, &state.uvs[(size_t)uvAt * 2], 8);
    if (normalAt >= 0 && (size_t)normalAt * 3 + 2 < state.normals.size())
        memcpy(vertex.normal, &state.normals[(size_t)normalAt * 3], 12);
    else
        state.anyN = false;
    return true;
}

static void obj_face(std::istringstream& lineStream, ObjState& state, ImpScene& scene) {
    if (!state.surfOf.count(state.mat)) {
        state.surfOf[state.mat] = scene.surf.size();
        scene.surf.push_back({});
    }
    std::vector<ImpVert> poly;
    std::string word;
    while (lineStream >> word) {
        ImpVert vertex;
        if (obj_corner(word, state, vertex))
            poly.push_back(vertex);
    }
    ImpBuilder& builder = imp_builder(state.builders, scene.surf, state.surfOf[state.mat]);
    for (size_t fan = 1; fan + 1 < poly.size(); fan++) {
        builder.corner(poly[0]);
        builder.corner(poly[fan]);
        builder.corner(poly[fan + 1]);
    }
}

static void obj_line(const std::string& line, const fs::path& dir, ObjState& state, std::map<std::string, ObjMtl>& mtls,
                     ImpScene& scene) {
    std::istringstream lineStream(line);
    std::string keyword;
    lineStream >> keyword;
    if (keyword == "v") {
        float posX;
        float posY;
        float posZ;
        lineStream >> posX >> posY >> posZ;
        state.positions.insert(state.positions.end(), {posX, posY, posZ});
    } else if (keyword == "vt") {
        float texU = 0;
        float texV = 0;
        lineStream >> texU >> texV;
        state.uvs.insert(state.uvs.end(), {texU, 1 - texV});
    } else if (keyword == "vn") {
        float normX;
        float normY;
        float normZ;
        lineStream >> normX >> normY >> normZ;
        state.normals.insert(state.normals.end(), {normX, normY, normZ});
    } else if (keyword == "mtllib") {
        std::string libName;
        std::getline(lineStream, libName);
        while (!libName.empty() && isspace((unsigned char)libName[0]))
            libName.erase(0, 1);
        while (!libName.empty() && isspace((unsigned char)libName.back()))
            libName.pop_back();
        obj_load_mtl(dir, libName, mtls);
    } else if (keyword == "usemtl") {
        lineStream >> state.mat;
    } else if (keyword == "f")
        obj_face(lineStream, state, scene);
}

// One surface per material.
void imp_obj(const fs::path& file, ImpScene& scene) {
    std::vector<uint8_t> bytes;
    if (!file_bytes(file, bytes)) {
        scene.err = "cannot open the file";
        return;
    }
    std::string text(bytes.begin(), bytes.end());
    fs::path dir = file.parent_path();
    std::map<std::string, ObjMtl> mtls;
    ObjState state;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() < 2 || line[0] == '#')
            continue;
        obj_line(line, dir, state, mtls, scene);
    }
    for (auto& [name, surfaceIndex] : state.surfOf) {
        ImpSurf& surface = scene.surf[surfaceIndex];
        surface.name = name;
        auto it = mtls.find(name);
        if (it != mtls.end()) {
            surface.albedo = it->second.kd;
            surface.normal = it->second.bump;
            surface.rough = it->second.pr;
            surface.metal = it->second.pm;
            memcpy(surface.color, it->second.color, 16);
        }
        if (!state.anyN)
            imp_normals(surface);
    }
    if (!state.anyN)
        scene.note += "normals computed (the file has none). ";
    for (auto& surface : scene.surf)
        surface.alphaAuto = true;
}

static void json_skip_space(const char*& cursor, const char* end) {
    while (cursor < end && isspace((unsigned char)*cursor))
        cursor++;
}

static bool json_object(const char*& cursor, const char* end, JVal& value, int depth) {
    value.type = JVal::OBJ;
    cursor++;
    json_skip_space(cursor, end);
    if (cursor < end && *cursor == '}') {
        cursor++;
        return true;
    }
    for (;;) {
        JVal key;
        JVal item;
        json_skip_space(cursor, end);
        if (!json_parse(cursor, end, key, depth + 1) || key.type != JVal::STR)
            return false;
        json_skip_space(cursor, end);
        if (cursor >= end || *cursor != ':')
            return false;
        cursor++;
        if (!json_parse(cursor, end, item, depth + 1))
            return false;
        value.members.push_back({key.text, std::move(item)});
        json_skip_space(cursor, end);
        if (cursor < end && *cursor == ',') {
            cursor++;
            continue;
        }
        if (cursor < end && *cursor == '}') {
            cursor++;
            return true;
        }
        return false;
    }
}

static bool json_array(const char*& cursor, const char* end, JVal& value, int depth) {
    value.type = JVal::ARR;
    cursor++;
    json_skip_space(cursor, end);
    if (cursor < end && *cursor == ']') {
        cursor++;
        return true;
    }
    for (;;) {
        JVal item;
        if (!json_parse(cursor, end, item, depth + 1))
            return false;
        value.items.push_back(std::move(item));
        json_skip_space(cursor, end);
        if (cursor < end && *cursor == ',') {
            cursor++;
            continue;
        }
        if (cursor < end && *cursor == ']') {
            cursor++;
            return true;
        }
        return false;
    }
}

// A \uXXXX escape becomes UTF-8; false when the string does not end.
static bool json_string(const char*& cursor, const char* end, JVal& value) {
    value.type = JVal::STR;
    cursor++;
    while (cursor < end && *cursor != '"') {
        if (*cursor == '\\' && cursor + 1 < end) {
            cursor++;
            char escaped = *cursor++;
            if (escaped == 'n')
                value.text += '\n';
            else if (escaped == 't')
                value.text += '\t';
            else if (escaped == 'u' && cursor + 4 <= end) {
                unsigned code = (unsigned)strtoul(std::string(cursor, 4).c_str(), nullptr, 16);
                cursor += 4;
                if (code < 0x80)
                    value.text += (char)code;
                else if (code < 0x800) {
                    value.text += (char)(0xC0 | code >> 6);
                    value.text += (char)(0x80 | (code & 63));
                } else {
                    value.text += (char)(0xE0 | code >> 12);
                    value.text += (char)(0x80 | ((code >> 6) & 63));
                    value.text += (char)(0x80 | (code & 63));
                }
            } else
                value.text += escaped;
        } else
            value.text += *cursor++;
    }
    if (cursor >= end)
        return false;
    cursor++;
    return true;
}

bool json_parse(const char*& cursor, const char* end, JVal& value, int depth) {
    json_skip_space(cursor, end);
    if (cursor >= end || depth > 200)
        return false;
    if (*cursor == '{')
        return json_object(cursor, end, value, depth);
    if (*cursor == '[')
        return json_array(cursor, end, value, depth);
    if (*cursor == '"')
        return json_string(cursor, end, value);
    // true, false, null, or a number.
    if (!strncmp(cursor, "true", 4)) {
        value.type = JVal::BOOL;
        value.number = 1;
        cursor += 4;
        return true;
    }
    if (!strncmp(cursor, "false", 5)) {
        value.type = JVal::BOOL;
        cursor += 5;
        return true;
    }
    if (!strncmp(cursor, "null", 4)) {
        cursor += 4;
        return true;
    }
    char* numberEnd = nullptr;
    value.number = strtod(cursor, &numberEnd);
    if (numberEnd == cursor)
        return false;
    value.type = JVal::NUM;
    cursor = numberEnd;
    return true;
}
// Standard or URL-safe; other characters are skipped.
static std::vector<uint8_t> base64(const std::string& text, size_t from) {
    std::vector<uint8_t> out;
    unsigned acc = 0;
    int bits = 0;
    for (size_t index = from; index < text.size(); index++) {
        char letter = text[index];
        int value = letter >= 'A' && letter <= 'Z'   ? letter - 'A'
                    : letter >= 'a' && letter <= 'z' ? letter - 'a' + 26
                    : letter >= '0' && letter <= '9' ? letter - '0' + 52
                    : letter == '+' || letter == '-' ? 62
                    : letter == '/' || letter == '_' ? 63
                                                     : -1;
        if (value < 0)
            continue;
        acc = acc << 6 | (unsigned)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)(acc >> bits));
        }
    }
    return out;
}
static std::string uri_decode(const std::string& text) {
    std::string out;
    for (size_t index = 0; index < text.size(); index++) {
        if (text[index] == '%' && index + 2 < text.size()) {
            out += (char)strtoul(text.substr(index + 1, 2).c_str(), nullptr, 16);
            index += 2;
        } else
            out += text[index];
    }
    return out;
}

struct GltfTarget {
    ImpScene* sc;
    std::map<int, size_t> surfOfMat;
    std::vector<std::unique_ptr<ImpBuilder>> builders;
    std::map<int, std::string> imageSrc;
};

struct GltfFile {
    JVal gltf;
    std::vector<std::vector<uint8_t>> buffers;
    fs::path dir;
    SceneDoc* scene = nullptr;
    int skipped = 0;
    std::map<int, size_t> meshTarget;
    std::vector<std::unique_ptr<GltfTarget>> targets;
};

// A GLB is a header, then a JSON chunk and a BIN chunk.
static void gltf_chunks(const std::vector<uint8_t>& bytes, std::string& json, std::vector<uint8_t>& glbBin) {
    if (bytes.size() >= 20 && !memcmp(bytes.data(), "glTF", 4)) {
        size_t at = 12;
        while (at + 8 <= bytes.size()) {
            uint32_t len;
            uint32_t type;
            memcpy(&len, &bytes[at], 4);
            memcpy(&type, &bytes[at + 4], 4);
            if (at + 8 + len > bytes.size())
                break;
            if (type == 0x4E4F534A)
                json.assign((const char*)&bytes[at + 8], len);
            else if (type == 0x004E4942)
                glbBin.assign(bytes.begin() + at + 8, bytes.begin() + at + 8 + len);
            at += 8 + ((len + 3) & ~3u);
        }
    } else
        json.assign(bytes.begin(), bytes.end());
}

// The GLB's own, embedded data URIs or files beside the model.
static void gltf_buffers(GltfFile& file, const std::vector<uint8_t>& glbBin) {
    for (auto& buffer : file.gltf["buffers"].items) {
        std::vector<uint8_t> data;
        const std::string& uri = buffer["uri"].text;
        if (uri.empty())
            data = glbBin;
        else if (uri.rfind("data:", 0) == 0)
            data = base64(uri, uri.find(',') + 1);
        else
            file_bytes(file.dir / fs::u8path(uri_decode(uri)), data);
        file.buffers.push_back(std::move(data));
    }
}

// stride 0: tightly packed.
static std::pair<const uint8_t*, size_t> gltf_view(const GltfFile& file, int viewIndex, size_t& stride) {
    const JVal& bufferView = file.gltf["bufferViews"][(size_t)viewIndex];
    int bufferIndex = bufferView["buffer"].as_int();
    if (viewIndex < 0 || bufferIndex < 0 || (size_t)bufferIndex >= file.buffers.size())
        return {nullptr, 0};
    size_t offset = (size_t)bufferView["byteOffset"].as_double(0);
    size_t length = (size_t)bufferView["byteLength"].as_double(0);
    stride = (size_t)bufferView["byteStride"].as_double(0);
    if (offset + length > file.buffers[bufferIndex].size())
        return {nullptr, 0};
    return {file.buffers[bufferIndex].data() + offset, length};
}

// Component types: 5126 float, 5125 u32, 5123 u16, 5122 s16, 5121 u8, else s8.
static double gltf_component(const uint8_t* src, int componentType, bool norm) {
    double value = 0;
    if (componentType == 5126) {
        float asFloat;
        memcpy(&asFloat, src, 4);
        value = asFloat;
    } else if (componentType == 5125) {
        uint32_t raw;
        memcpy(&raw, src, 4);
        value = raw;
    } else if (componentType == 5123) {
        uint16_t raw;
        memcpy(&raw, src, 2);
        value = norm ? raw / 65535.0 : raw;
    } else if (componentType == 5122) {
        int16_t raw;
        memcpy(&raw, src, 2);
        value = norm ? std::max(raw / 32767.0, -1.0) : raw;
    } else if (componentType == 5121) {
        value = norm ? *src / 255.0 : *src;
    } else {
        value = norm ? std::max((int8_t)*src / 127.0, -1.0) : (int8_t)*src;
    }
    return value;
}

// comps per element; normalised ints are scaled.
static bool gltf_accessor(const GltfFile& file, int accessorIndex, int comps, std::vector<double>& out) {
    if (accessorIndex < 0)
        return false;
    const JVal& acc = file.gltf["accessors"][(size_t)accessorIndex];
    size_t stride = 0;
    auto [ptr, len] = gltf_view(file, acc["bufferView"].as_int(), stride);
    int componentType = acc["componentType"].as_int();
    int count = acc["count"].as_int(0);
    size_t offset = (size_t)acc["byteOffset"].as_double(0);
    bool norm = acc["normalized"].type == JVal::BOOL && acc["normalized"].number != 0;
    size_t componentSize = componentType == 5126 || componentType == 5125   ? 4
                           : componentType == 5123 || componentType == 5122 ? 2
                                                                            : 1;
    if (!stride)
        stride = componentSize * comps;
    if (!ptr || count <= 0 || offset + (size_t)(count - 1) * stride + componentSize * comps > len)
        return false;
    out.resize((size_t)count * comps);
    for (int element = 0; element < count; element++)
        for (int component = 0; component < comps; component++)
            out[(size_t)element * comps + component] = gltf_component(
                ptr + offset + (size_t)element * stride + component * componentSize, componentType, norm);
    return true;
}

// A file path, or "#<k>" for an image embedded in the target.
static std::string gltf_image(const GltfFile& file, GltfTarget& target, const JVal& texInfo) {
    ImpScene& sc = *target.sc;
    auto& imageSrc = target.imageSrc;
    int textureIndex = texInfo["index"].as_int();
    if (textureIndex < 0)
        return "";
    int imageIndex = file.gltf["textures"][(size_t)textureIndex]["source"].as_int();
    if (imageIndex < 0)
        return "";
    auto it = imageSrc.find(imageIndex);
    if (it != imageSrc.end())
        return it->second;
    const JVal& imageJson = file.gltf["images"][(size_t)imageIndex];
    std::string result;
    if (imageJson.has("uri")) {
        const std::string& uri = imageJson["uri"].text;
        if (uri.rfind("data:", 0) == 0) {
            sc.embedded.push_back(base64(uri, uri.find(',') + 1));
            result = "#" + std::to_string(sc.embedded.size() - 1);
        } else
            result = imp_find_texture(file.dir, uri_decode(uri));
    } else {
        size_t stride = 0;
        auto [ptr, len] = gltf_view(file, imageJson["bufferView"].as_int(), stride);
        if (ptr) {
            sc.embedded.push_back(std::vector<uint8_t>(ptr, ptr + len));
            result = "#" + std::to_string(sc.embedded.size() - 1);
        }
    }
    return imageSrc[imageIndex] = result;
}

// Made with the material's textures on first use.
static size_t gltf_surface(const GltfFile& file, GltfTarget& target, int mat, int lod) {
    ImpScene& sc = *target.sc;
    int key = mat + lod * 1000000;
    if (!target.surfOfMat.count(key)) {
        target.surfOfMat[key] = sc.surf.size();
        sc.surf.push_back({});
        ImpSurf& surface = sc.surf.back();
        surface.lod = lod;
        if (file.scene)
            surface.materialKey = "gltf:" + std::to_string(mat);
        const JVal& material = file.gltf["materials"][(size_t)std::max(mat, 0)];
        const JVal& pbr = material["pbrMetallicRoughness"];
        surface.name = (lod ? "lod" + std::to_string(lod) + "_" : std::string()) +
                       (mat >= 0 && !material["name"].text.empty() ? material["name"].text
                                                                   : "material_" + std::to_string(std::max(mat, 0)));
        if (mat >= 0) {
            // glTF keeps roughness in green and metalness in blue of one texture.
            surface.albedo = gltf_image(file, target, pbr["baseColorTexture"]);
            surface.normal = gltf_image(file, target, material["normalTexture"]);
            surface.rough = surface.metal = gltf_image(file, target, pbr["metallicRoughnessTexture"]);
            surface.roughCh = 1;
            surface.metalCh = 0;
            if (pbr["baseColorFactor"].items.size() == 4)
                for (int channel = 0; channel < 4; channel++)
                    surface.color[channel] = (float)pbr["baseColorFactor"][(size_t)channel].as_double(1);
            surface.alphaTest = material["alphaMode"].text == "MASK" || material["alphaMode"].text == "BLEND";
            surface.twoSided = material["doubleSided"].type == JVal::BOOL && material["doubleSided"].number != 0;
        }
    }
    return target.surfOfMat[key];
}

static void gltf_primitive(GltfFile& file, const JVal& prim, const M4d& world, GltfTarget& target, int lod) {
    ImpScene& sc = *target.sc;
    std::vector<double> positions;
    std::vector<double> normals;
    std::vector<double> uvs;
    std::vector<double> indices;
    const JVal& attributes = prim["attributes"];
    if (!gltf_accessor(file, attributes["POSITION"].as_int(), 3, positions)) {
        file.skipped++;
        return;
    }
    bool hasN = gltf_accessor(file, attributes["NORMAL"].as_int(), 3, normals);
    bool hasT = gltf_accessor(file, attributes["TEXCOORD_0"].as_int(), 2, uvs);
    // Without indices the vertices are the triangles' corners in order.
    if (!gltf_accessor(file, prim["indices"].as_int(), 1, indices)) {
        indices.resize(positions.size() / 3);
        for (size_t index = 0; index < indices.size(); index++)
            indices[index] = (double)index;
    }
    size_t surfaceIndex = gltf_surface(file, target, prim["material"].as_int(), lod);
    ImpBuilder& builder = imp_builder(target.builders, sc.surf, surfaceIndex);
    size_t first = sc.surf[surfaceIndex].indices.size();
    for (size_t tri = 0; tri + 2 < indices.size(); tri += 3)
        for (int corner = 0; corner < 3; corner++) {
            size_t vertexIndex = (size_t)indices[tri + corner];
            if (vertexIndex * 3 + 2 >= positions.size())
                continue;
            ImpVert vertex{};
            world.point(&positions[vertexIndex * 3], vertex.position);
            if (hasN && vertexIndex * 3 + 2 < normals.size())
                world.normal(&normals[vertexIndex * 3], vertex.normal);
            if (hasT && vertexIndex * 2 + 1 < uvs.size()) {
                vertex.uv[0] = (float)uvs[vertexIndex * 2];
                vertex.uv[1] = (float)uvs[vertexIndex * 2 + 1];
            }
            builder.corner(vertex);
        }
    // No normals in the file: compute them for the triangles just added.
    if (!hasN) {
        ImpSurf added;
        added.vertices = sc.surf[surfaceIndex].vertices;
        added.indices.assign(sc.surf[surfaceIndex].indices.begin() + first, sc.surf[surfaceIndex].indices.end());
        imp_normals(added);
        for (size_t index = first; index < sc.surf[surfaceIndex].indices.size(); index++)
            memcpy(sc.surf[surfaceIndex].vertices[sc.surf[surfaceIndex].indices[index]].normal,
                   added.vertices[sc.surf[surfaceIndex].indices[index]].normal, 12);
    }
}

static void gltf_emit(GltfFile& file, int meshIndex, const M4d& world, GltfTarget& target, int lod = 0) {
    for (auto& prim : file.gltf["meshes"][(size_t)meshIndex]["primitives"].items) {
        // Only triangle lists (mode 4) are read.
        if (prim["mode"].as_int(4) != 4) {
            file.skipped++;
            continue;
        }
        gltf_primitive(file, prim, world, target, lod);
    }
}

static M4d gltf_rotation(double qx, double qy, double qz, double qw) {
    M4d rotationMatrix;
    rotationMatrix.cells[0] = 1 - 2 * (qy * qy + qz * qz);
    rotationMatrix.cells[1] = 2 * (qx * qy + qz * qw);
    rotationMatrix.cells[2] = 2 * (qx * qz - qy * qw);
    rotationMatrix.cells[4] = 2 * (qx * qy - qz * qw);
    rotationMatrix.cells[5] = 1 - 2 * (qx * qx + qz * qz);
    rotationMatrix.cells[6] = 2 * (qy * qz + qx * qw);
    rotationMatrix.cells[8] = 2 * (qx * qz + qy * qw);
    rotationMatrix.cells[9] = 2 * (qy * qz - qx * qw);
    rotationMatrix.cells[10] = 1 - 2 * (qx * qx + qy * qy);
    return rotationMatrix;
}

// A matrix, or translation x rotation (a quaternion) x scale.
static M4d gltf_local(const JVal& nodeJson) {
    M4d local;
    if (nodeJson.has("matrix") && nodeJson["matrix"].items.size() == 16)
        for (int index = 0; index < 16; index++)
            local.cells[index] = nodeJson["matrix"][(size_t)index].as_double();
    else {
        const JVal& translation = nodeJson["translation"];
        const JVal& rotation = nodeJson["rotation"];
        const JVal& scaling = nodeJson["scale"];
        M4d rotationMatrix;
        if (rotation.items.size() == 4)
            rotationMatrix = gltf_rotation(rotation[0].as_double(), rotation[1].as_double(), rotation[2].as_double(),
                                           rotation[3].as_double(1));
        local = M4d::translate(translation[0].as_double(), translation[1].as_double(), translation[2].as_double()) *
                rotationMatrix *
                (scaling.items.size() == 3
                     ? M4d::scale(scaling[0].as_double(1), scaling[1].as_double(1), scaling[2].as_double(1))
                     : M4d());
    }
    return local;
}

// Where a node's mesh goes: its world transform, or with EXT_mesh_gpu_instancing (foliage from Unreal's exporter)
// every instance transform.
static std::vector<M4d> gltf_placements(const GltfFile& file, const JVal& nodeJson, int meshIndex, const M4d& world) {
    std::vector<M4d> placements{world};
    const JVal& instancing = nodeJson["extensions"]["EXT_mesh_gpu_instancing"]["attributes"];
    if (meshIndex >= 0 && instancing.type == JVal::OBJ) {
        std::vector<double> moves;
        std::vector<double> turns;
        std::vector<double> sizes;
        bool hasMove = gltf_accessor(file, instancing["TRANSLATION"].as_int(), 3, moves);
        bool hasTurn = gltf_accessor(file, instancing["ROTATION"].as_int(), 4, turns);
        bool hasSize = gltf_accessor(file, instancing["SCALE"].as_int(), 3, sizes);
        size_t count = hasMove ? moves.size() / 3 : hasTurn ? turns.size() / 4 : hasSize ? sizes.size() / 3 : 0;
        if (count)
            placements.clear();
        for (size_t instance = 0; instance < count; instance++) {
            M4d turn;
            if (hasTurn && instance * 4 + 3 < turns.size())
                turn = gltf_rotation(turns[instance * 4], turns[instance * 4 + 1], turns[instance * 4 + 2],
                                     turns[instance * 4 + 3]);
            M4d move = hasMove && instance * 3 + 2 < moves.size()
                           ? M4d::translate(moves[instance * 3], moves[instance * 3 + 1], moves[instance * 3 + 2])
                           : M4d();
            M4d size = hasSize && instance * 3 + 2 < sizes.size()
                           ? M4d::scale(sizes[instance * 3], sizes[instance * 3 + 1], sizes[instance * 3 + 2])
                           : M4d();
            placements.push_back(world * move * turn * size);
        }
    }
    return placements;
}

// Scene: reads a mesh once into its own ImpScene (with its detail levels and extras), then adds an instance per
// placement.
static void gltf_scene_mesh(GltfFile& file, int meshIndex, const JVal& nodeJson, const std::vector<M4d>& placements) {
    SceneDoc* scene = file.scene;
    const JVal& meshJson = file.gltf["meshes"][(size_t)meshIndex];
    if (!file.meshTarget.count(meshIndex)) {
        file.meshTarget[meshIndex] = scene->meshes.size();
        scene->meshes.push_back({});
        scene->meshNames.push_back(meshJson["name"].text.empty() ? "mesh_" + std::to_string(meshIndex)
                                                                 : meshJson["name"].text);
        file.targets.push_back(nullptr);
    }
    size_t targetIndex = file.meshTarget[meshIndex];
    if (!file.targets[targetIndex]) {
        file.targets[targetIndex] = std::make_unique<GltfTarget>();
        file.targets[targetIndex]->sc = &scene->meshes[targetIndex];
        // extras.lod_level: the detail level the mesh itself draws at; 2 = only when small on screen (an
        // empty LOD0 / LOD1 draws nothing, the game falls back towards LOD0): a merged building's far proxy.
        gltf_emit(file, meshIndex, M4d(), *file.targets[targetIndex],
                  std::clamp(meshJson["extras"]["lod_level"].as_int(0), 0, 2));
        if (meshJson["extras"]["collision"].type == JVal::BOOL && meshJson["extras"]["collision"].number == 0)
            scene->meshes[targetIndex].collision = false;
        // extras.lod_switch: the model's own screen sizes (merged buildings).
        const JVal& own = meshJson["extras"]["lod_switch"];
        for (size_t level = 0; level < 3 && level < own.items.size(); level++)
            scene->meshes[targetIndex].lodSwitch[level] = (float)own[level].as_double(-1);
        // extras.lods: the meshes of its lower detail levels.
        int lod = 1;
        for (auto& lower : meshJson["extras"]["lods"].items)
            if (lod <= 2 && lower.as_int() >= 0)
                gltf_emit(file, lower.as_int(), M4d(), *file.targets[targetIndex], lod++);
    }
    for (auto& placement : placements)
        scene->inst.push_back({(int)targetIndex, placement, nodeJson["name"].text});
}

// A node's transform is parent x local.
static void gltf_node(GltfFile& file, GltfTarget& merged, int nodeIndex, const M4d& parent, int depth) {
    if (nodeIndex < 0 || depth > 64)
        return;
    const JVal& nodeJson = file.gltf["nodes"][(size_t)nodeIndex];
    M4d world = parent * gltf_local(nodeJson);
    int meshIndex = nodeJson["mesh"].as_int();
    std::vector<M4d> placements = gltf_placements(file, nodeJson, meshIndex, world);
    // One model: bake the mesh at every placement.
    if (meshIndex >= 0 && !file.scene)
        for (auto& placement : placements)
            gltf_emit(file, meshIndex, placement, merged);
    else if (meshIndex >= 0)
        gltf_scene_mesh(file, meshIndex, nodeJson, placements);
    for (auto& child : nodeJson["children"].items)
        gltf_node(file, merged, child.as_int(), world, depth + 1);
}

// scene == nullptr: every node baked into sc (one model). scene set: one ImpScene per glTF mesh in its own space,
// every node with a mesh an instance; materials keyed gltf:<index> for sharing.
void gltf_read(const fs::path& path, ImpScene& sc, SceneDoc* scene) {
    std::vector<uint8_t> bytes;
    if (!file_bytes(path, bytes)) {
        sc.err = "cannot open the file";
        return;
    }
    GltfFile file;
    file.dir = path.parent_path();
    file.scene = scene;
    std::string json;
    std::vector<uint8_t> glbBin;
    gltf_chunks(bytes, json, glbBin);
    const char* cursor = json.c_str();
    if (!json_parse(cursor, cursor + json.size(), file.gltf) || file.gltf.type != JVal::OBJ) {
        sc.err = "not a glTF file (JSON does not parse)";
        return;
    }
    for (auto& ext : file.gltf["extensionsRequired"].items)
        if (ext.text == "KHR_draco_mesh_compression" || ext.text == "EXT_meshopt_compression") {
            sc.err = "compressed glTF (" + ext.text + ") is not supported: export without mesh compression";
            return;
        }
    gltf_buffers(file, glbBin);
    GltfTarget merged{&sc};
    // Walk the default scene's root nodes (or every node when the file has no scenes).
    const JVal& scenes = file.gltf["scenes"];
    int sceneIndex = file.gltf["scene"].as_int(0);
    if (scenes.items.empty()) {
        for (size_t index = 0; index < file.gltf["nodes"].items.size(); index++)
            gltf_node(file, merged, (int)index, M4d(), 0);
    } else
        for (auto& root : scenes[(size_t)sceneIndex]["nodes"].items)
            gltf_node(file, merged, root.as_int(), M4d(), 0);
    if (file.skipped)
        sc.note += std::to_string(file.skipped) + " primitives skipped (not triangles, or unreadable). ";
}

void imp_gltf(const fs::path& file, ImpScene& sc) {
    gltf_read(file, sc, nullptr);
}

// zlib / deflate decoder (FBX compresses its arrays with it): canonical Huffman decoding as in zlib's puff.
struct Inflate {
    const uint8_t* in;
    size_t size, at = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    std::vector<uint8_t>& out;
    bool bad = false;
    Inflate(const uint8_t* data, size_t length, std::vector<uint8_t>& output) : in(data), size(length), out(output) {
    }
    // Reads need bits, lowest first; sets bad at the end of the input.
    int bits(int need) {
        uint32_t buffer = bitbuf;
        while (bitcnt < need) {
            if (at >= size) {
                bad = true;
                return 0;
            }
            buffer |= (uint32_t)in[at++] << bitcnt;
            bitcnt += 8;
        }
        bitbuf = buffer >> need;
        bitcnt -= need;
        return (int)(buffer & ((1u << need) - 1));
    }
    // A Huffman table: how many codes have each length, and the symbols sorted by code.
    struct Huff {
        short count[16], symbol[288];
    };
    // Builds a table from the code length of each of count symbols.
    static void build(Huff& huff, const short* lengths, int count) {
        for (int length = 0; length < 16; length++)
            huff.count[length] = 0;
        for (int symbol = 0; symbol < count; symbol++)
            huff.count[lengths[symbol]]++;
        short offs[16];
        offs[1] = 0;
        for (int length = 1; length < 15; length++)
            offs[length + 1] = offs[length] + huff.count[length];
        for (int symbol = 0; symbol < count; symbol++)
            if (lengths[symbol])
                huff.symbol[offs[lengths[symbol]]++] = (short)symbol;
        huff.count[0] = 0;
    }
    // Decodes one symbol; -1 on bad data.
    int decode(const Huff& huff) {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= 15; len++) {
            code |= bits(1);
            if (bad)
                return -1;
            int count = huff.count[len];
            if (code - count < first)
                return huff.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        bad = true;
        return -1;
    }
    // Decodes one compressed block: literal bytes and (length, distance) copies of earlier output, until symbol 256.
    void codes(const Huff& lengthCodes, const Huff& distCodes) {
        // Base lengths / distances and their extra bits, per symbol.
        static const short lens[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258},
                           lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dists[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                        33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577},
                           dext[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lengthCodes);
            if (bad)
                return;
            if (sym < 256)
                out.push_back((uint8_t)sym);
            else if (sym == 256)
                return;
            else {
                sym -= 257;
                if (sym >= 29) {
                    bad = true;
                    return;
                }
                int len = lens[sym] + bits(lext[sym]);
                int distSym = decode(distCodes);
                if (bad || distSym >= 30) {
                    bad = true;
                    return;
                }
                size_t dist = (size_t)dists[distSym] + bits(dext[distSym]);
                if (bad || dist > out.size()) {
                    bad = true;
                    return;
                }
                size_t from = out.size() - dist;
                for (int copy = 0; copy < len; copy++)
                    out.push_back(out[from + copy]);
            }
        }
    }
    // Decodes the whole stream (skipping the 2-byte zlib header if there is one); false on bad data.
    bool run(bool zlibHeader) {
        if (zlibHeader)
            at = 2;
        for (int last = 0; !last && !bad;) {
            last = bits(1);
            int type = bits(2);
            if (type == 0) {
                // Stored block: a length, its complement, then raw bytes.
                bitbuf = 0;
                bitcnt = 0;
                if (at + 4 > size)
                    return false;
                size_t len = in[at] | in[at + 1] << 8;
                at += 4;
                if (at + len > size)
                    return false;
                out.insert(out.end(), in + at, in + at + len);
                at += len;
            } else if (type == 1) {
                // Fixed Huffman codes.
                short lengths[288];
                int symbol = 0;
                for (; symbol < 144; symbol++)
                    lengths[symbol] = 8;
                for (; symbol < 256; symbol++)
                    lengths[symbol] = 9;
                for (; symbol < 280; symbol++)
                    lengths[symbol] = 7;
                for (; symbol < 288; symbol++)
                    lengths[symbol] = 8;
                Huff lengthCodes;
                Huff distCodes;
                build(lengthCodes, lengths, 288);
                short distLengths[30];
                for (int distSym = 0; distSym < 30; distSym++)
                    distLengths[distSym] = 5;
                build(distCodes, distLengths, 30);
                codes(lengthCodes, distCodes);
            } else if (type == 2) {
                // Dynamic Huffman codes: the code lengths come first, themselves Huffman coded.
                static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                int nlen = bits(5) + 257;
                int ndist = bits(5) + 1;
                int ncode = bits(4) + 4;
                short codeLengths[320] = {0};
                if (nlen > 286 || ndist > 30)
                    return false;
                for (int index = 0; index < ncode; index++)
                    codeLengths[order[index]] = (short)bits(3);
                Huff lengthLengths;
                build(lengthLengths, codeLengths, 19);
                // Symbols 16-18 repeat the previous length or zero.
                short lengths[320];
                int idx = 0;
                while (idx < nlen + ndist) {
                    int sym = decode(lengthLengths);
                    if (bad)
                        return false;
                    if (sym < 16)
                        lengths[idx++] = (short)sym;
                    else {
                        int len = 0;
                        int rep = sym == 16 ? 3 + bits(2) : sym == 17 ? 3 + bits(3) : 11 + bits(7);
                        if (sym == 16) {
                            if (!idx)
                                return false;
                            len = lengths[idx - 1];
                        }
                        if (idx + rep > nlen + ndist)
                            return false;
                        while (rep--)
                            lengths[idx++] = (short)len;
                    }
                }
                Huff lengthCodes;
                Huff distCodes;
                build(lengthCodes, lengths, nlen);
                build(distCodes, lengths + nlen, ndist);
                codes(lengthCodes, distCodes);
            } else
                return false;
        }
        return !bad;
    }
};

struct FProp {
    char type = 0;
    int64_t integer = 0;
    double number = 0;
    std::string text;
    std::vector<double> doubles;
    std::vector<int64_t> ints;
    std::vector<uint8_t> raw;
};
struct FNode {
    std::string name;
    std::vector<FProp> props;
    std::vector<FNode> kids;
    const FNode* child(const char* childName) const {
        for (auto& kid : kids)
            if (kid.name == childName)
                return &kid;
        return nullptr;
    }
    int64_t id() const {
        return props.empty() ? 0 : props[0].integer;
    }
    std::string str(size_t index) const {
        return index < props.size() ? props[index].text : "";
    }
};
// 0 past the end; moves past it.
static uint64_t fbx_number(const std::vector<uint8_t>& bytes, size_t& at, size_t size) {
    uint64_t value = 0;
    if (at + size <= bytes.size())
        memcpy(&value, &bytes[at], size);
    at += size;
    return value;
}

// count, encoding (1 = zlib compressed), stored length, then the elements; false with err set when it is damaged.
static bool fbx_array(const std::vector<uint8_t>& bytes, size_t& at, FProp& prop, std::string& err) {
    size_t count = (size_t)fbx_number(bytes, at, 4);
    size_t encoding = (size_t)fbx_number(bytes, at, 4);
    size_t storedLen = (size_t)fbx_number(bytes, at, 4);
    size_t elementSize = prop.type == 'd' || prop.type == 'l' ? 8 : prop.type == 'b' ? 1 : 4;
    if (at + storedLen > bytes.size()) {
        err = "damaged FBX array";
        return false;
    }
    std::vector<uint8_t> raw;
    const uint8_t* src = &bytes[at];
    if (encoding == 1) {
        raw.reserve(count * elementSize);
        Inflate inflater(src, storedLen, raw);
        if (!inflater.run(true) || raw.size() < count * elementSize) {
            err = "cannot decompress an FBX array";
            return false;
        }
        src = raw.data();
    } else if (storedLen < count * elementSize) {
        err = "short FBX array";
        return false;
    }
    if (prop.type == 'd' || prop.type == 'f') {
        prop.doubles.resize(count);
        for (size_t element = 0; element < count; element++) {
            if (elementSize == 8)
                memcpy(&prop.doubles[element], src + element * 8, 8);
            else {
                float asFloat;
                memcpy(&asFloat, src + element * 4, 4);
                prop.doubles[element] = asFloat;
            }
        }
    } else {
        prop.ints.resize(count);
        for (size_t element = 0; element < count; element++) {
            if (elementSize == 8)
                memcpy(&prop.ints[element], src + element * 8, 8);
            else if (elementSize == 4) {
                int32_t value32;
                memcpy(&value32, src + element * 4, 4);
                prop.ints[element] = value32;
            } else
                prop.ints[element] = src[element];
        }
    }
    at += storedLen;
    return true;
}

// False with err set when it is damaged or unknown.
static bool fbx_prop(const std::vector<uint8_t>& bytes, size_t& at, FProp& prop, std::string& err) {
    prop.type = (char)bytes[at++];
    switch (prop.type) {
        case 'Y':
            prop.integer = (int16_t)fbx_number(bytes, at, 2);
            break;
        case 'C':
            prop.integer = (int64_t)fbx_number(bytes, at, 1);
            break;
        case 'I':
            prop.integer = (int32_t)fbx_number(bytes, at, 4);
            break;
        case 'L':
            prop.integer = (int64_t)fbx_number(bytes, at, 8);
            break;
        case 'F': {
            uint32_t raw = (uint32_t)fbx_number(bytes, at, 4);
            float asFloat;
            memcpy(&asFloat, &raw, 4);
            prop.number = asFloat;
            break;
        }
        case 'D': {
            uint64_t raw = fbx_number(bytes, at, 8);
            memcpy(&prop.number, &raw, 8);
            break;
        }
        case 'S':
        case 'R': {
            size_t len = (size_t)fbx_number(bytes, at, 4);
            if (at + len > bytes.size()) {
                err = "damaged FBX string";
                return false;
            }
            if (prop.type == 'S')
                prop.text.assign((const char*)&bytes[at], len);
            else
                prop.raw.assign(bytes.begin() + at, bytes.begin() + at + len);
            at += len;
            break;
        }
        case 'f':
        case 'd':
        case 'l':
        case 'i':
        case 'b':
            return fbx_array(bytes, at, prop, err);
        default:
            err = std::string("unknown FBX property type '") + prop.type + "'";
            return false;
    }
    return true;
}

// False at the null record that ends a list, or with err set when the file is damaged. wide: version 7.5 and
// later use 64-bit header fields.
static bool fbx_node(const std::vector<uint8_t>& bytes, size_t& at, bool wide, FNode& node, int depth,
                     std::string& err) {
    // The record header: end offset, property count, property list size, name.
    size_t headerField = wide ? 8 : 4;
    uint64_t end = fbx_number(bytes, at, headerField);
    uint64_t nprops = fbx_number(bytes, at, headerField);
    fbx_number(bytes, at, headerField);
    if (at >= bytes.size())
        return false;
    size_t nameLen = bytes[at++];
    if (end == 0)
        return false;  // the null record that ends a list
    if (end > bytes.size() || at + nameLen > bytes.size() || depth > 64) {
        err = "damaged FBX record";
        return false;
    }
    node.name.assign((const char*)&bytes[at], nameLen);
    at += nameLen;
    for (uint64_t propIndex = 0; propIndex < nprops && at < bytes.size(); propIndex++) {
        FProp prop;
        if (!fbx_prop(bytes, at, prop, err))
            return false;
        node.props.push_back(std::move(prop));
    }
    while (at < end) {
        FNode kid;
        size_t before = at;
        if (!fbx_node(bytes, at, wide, kid, depth + 1, err)) {
            if (!err.empty())
                return false;
            at = std::max(at, before + (wide ? 25 : 13));
            break;
        }
        node.kids.push_back(std::move(kid));
    }
    at = (size_t)end;
    return true;
}

static bool fbx_load(const fs::path& file, ImpScene& sc, FNode& root, uint32_t& version) {
    std::vector<uint8_t> bytes;
    if (!file_bytes(file, bytes)) {
        sc.err = "cannot open the file";
        return false;
    }
    if (bytes.size() < 27 || memcmp(bytes.data(), "Kaydara FBX Binary  ", 20)) {
        sc.err = bytes.size() > 5 && !memcmp(bytes.data(), "; FBX", 5)
                     ? "ASCII FBX is not supported: export as binary FBX or glTF"
                     : "not a binary FBX file";
        return false;
    }
    memcpy(&version, &bytes[23], 4);
    bool wide = version >= 7500;
    size_t at = 27;
    std::string err;
    while (at + (wide ? 25 : 13) <= bytes.size()) {
        FNode kid;
        if (!fbx_node(bytes, at, wide, kid, 0, err))
            break;
        root.kids.push_back(std::move(kid));
    }
    if (!err.empty()) {
        sc.err = err;
        return false;
    }
    return true;
}

static bool fbx_prop70(const FNode* node, const char* name, double* values, int count) {
    const FNode* props70 = node ? node->child("Properties70") : nullptr;
    if (!props70)
        return false;
    for (auto& entry : props70->kids)
        if (entry.name == "P" && entry.str(0) == name && (int)entry.props.size() >= 4 + count) {
            for (int index = 0; index < count; index++) {
                const FProp& prop = entry.props[4 + index];
                values[index] = prop.type == 'D' || prop.type == 'F' ? prop.number : (double)prop.integer;
            }
            return true;
        }
    return false;
}

struct FbxTarget {
    ImpScene* sc;
    std::map<int64_t, size_t> surfOfMat;
    std::vector<std::unique_ptr<ImpBuilder>> builders;
};

struct FbxFile {
    std::map<int64_t, const FNode*> geo;
    std::map<int64_t, const FNode*> model;
    std::map<int64_t, const FNode*> material;
    std::map<int64_t, const FNode*> texture;
    std::map<int64_t, const FNode*> video;
    std::map<int64_t, int64_t> parentOf;
    std::map<int64_t, std::vector<int64_t>> matsOf;
    std::map<int64_t, std::vector<int64_t>> geoOf;
    std::map<int64_t, std::vector<std::pair<int64_t, std::string>>> texOf;
    std::map<int64_t, int64_t> videoOf;
    fs::path dir;
    SceneDoc* scene = nullptr;
    int meshes = 0;
};

static void fbx_index(FbxFile& file, const FNode& objects, const FNode* conns) {
    for (auto& object : objects.kids) {
        if (object.name == "Geometry")
            file.geo[object.id()] = &object;
        else if (object.name == "Model")
            file.model[object.id()] = &object;
        else if (object.name == "Material")
            file.material[object.id()] = &object;
        else if (object.name == "Texture")
            file.texture[object.id()] = &object;
        else if (object.name == "Video")
            file.video[object.id()] = &object;
    }
    if (conns)
        for (auto& conn : conns->kids) {
            if (conn.name != "C" || conn.props.size() < 3)
                continue;
            int64_t child = conn.props[1].integer;
            int64_t parent = conn.props[2].integer;
            std::string prop = conn.props.size() > 3 ? conn.props[3].text : "";
            if (file.model.count(child) && (file.model.count(parent) || parent == 0))
                file.parentOf[child] = parent;
            else if (file.geo.count(child) && file.model.count(parent))
                file.geoOf[parent].push_back(child);
            else if (file.material.count(child) && file.model.count(parent))
                file.matsOf[parent].push_back(child);
            else if (file.texture.count(child) && file.material.count(parent))
                file.texOf[parent].push_back({child, prop});
            else if (file.video.count(child) && file.texture.count(parent))
                file.videoOf[parent] = child;
        }
}

// Parents' transforms x translation x pre-rotation x rotation x scale.
static M4d fbx_world(const FbxFile& file, int64_t id, int depth) {
    auto it = file.model.find(id);
    if (it == file.model.end() || depth > 64)
        return M4d();
    double translation[3] = {0, 0, 0};
    double rotation[3] = {0, 0, 0};
    double scaling[3] = {1, 1, 1};
    double pre[3] = {0, 0, 0};
    fbx_prop70(it->second, "Lcl Translation", translation, 3);
    fbx_prop70(it->second, "Lcl Rotation", rotation, 3);
    fbx_prop70(it->second, "Lcl Scaling", scaling, 3);
    fbx_prop70(it->second, "PreRotation", pre, 3);
    M4d local = M4d::translate(translation[0], translation[1], translation[2]) *
                M4d::euler_xyz_deg(pre[0], pre[1], pre[2]) * M4d::euler_xyz_deg(rotation[0], rotation[1], rotation[2]) *
                M4d::scale(scaling[0], scaling[1], scaling[2]);
    auto parentIt = file.parentOf.find(id);
    return (parentIt != file.parentOf.end() && parentIt->second ? fbx_world(file, parentIt->second, depth + 1)
                                                                : M4d()) *
           local;
}

// An embedded image (Video content, "#<k>" in sc) or the file it names.
static std::string fbx_texture_source(FbxFile& file, ImpScene& sc, int64_t tid) {
    const FNode* textureNode = file.texture[tid];
    std::string src;
    auto videoIt = file.videoOf.find(tid);
    const FNode* content = videoIt != file.videoOf.end() ? file.video[videoIt->second]->child("Content") : nullptr;
    if (content && !content->props.empty() && content->props[0].raw.size() > 32) {
        sc.embedded.push_back(content->props[0].raw);
        src = "#" + std::to_string(sc.embedded.size() - 1);
    } else
        for (const char* key : {"RelativeFilename", "FileName"})
            if (src.empty())
                if (const FNode* fileName = textureNode->child(key))
                    src = imp_find_texture(file.dir, fileName->str(0));
    return src;
}

// The connection's property names the slot.
static void fbx_texture_slot(ImpSurf& surface, const std::string& prop, const std::string& src) {
    std::string lp = prop;
    for (auto& ch : lp)
        ch = (char)tolower((unsigned char)ch);
    if (lp.find("normal") != std::string::npos || lp.find("bump") != std::string::npos)
        surface.normal = src;
    else if (lp.find("diffuse") != std::string::npos || lp.find("basecolor") != std::string::npos ||
             lp.find("base_color") != std::string::npos)
        surface.albedo = src;
    else if (lp.find("rough") != std::string::npos) {
        surface.rough = src;
        surface.roughCh = 1;
    } else if (lp.find("metal") != std::string::npos) {
        // FBX exporters link a separate grey metalness image (unlike glTF's packed one): any channel works.
        surface.metal = src;
        surface.metalCh = 1;
    } else if (lp.find("shininess") != std::string::npos || lp.find("specular") != std::string::npos) {
        if (surface.rough.empty()) {
            surface.rough = src;
            surface.roughIsSmooth = true;
        }
    } else if (surface.albedo.empty())
        surface.albedo = src;
}

static size_t fbx_surface(FbxFile& file, FbxTarget& target, int64_t mat) {
    ImpScene& sc = *target.sc;
    auto& surfOfMat = target.surfOfMat;
    auto it = surfOfMat.find(mat);
    if (it != surfOfMat.end())
        return it->second;
    surfOfMat[mat] = sc.surf.size();
    sc.surf.push_back({});
    ImpSurf& newSurface = sc.surf.back();
    auto materialIt = file.material.find(mat);
    newSurface.alphaAuto = true;
    if (file.scene)
        newSurface.materialKey = "fbx:" + std::to_string(mat);
    // The name: up to the first zero byte, without the "Material::" prefix.
    std::string materialName = materialIt != file.material.end() ? materialIt->second->str(1) : "default";
    size_t zero = materialName.find('\0');
    if (zero != std::string::npos)
        materialName = materialName.substr(0, zero);
    if (materialName.rfind("Material::", 0) == 0)
        materialName = materialName.substr(10);
    newSurface.name = materialName.empty() ? "material" : materialName;
    if (materialIt != file.material.end()) {
        double color[3];
        if (fbx_prop70(materialIt->second, "DiffuseColor", color, 3))
            for (int channel = 0; channel < 3; channel++)
                newSurface.color[channel] = (float)color[channel];
        // Each texture: embedded image (Video content) or file; its slot is told by the connection's property.
        for (auto& [tid, prop] : file.texOf[mat]) {
            std::string src = fbx_texture_source(file, sc, tid);
            fbx_texture_slot(newSurface, prop, src);
        }
    }
    return surfOfMat[mat];
}

// idx: the index list, unless the reference is "Direct".
struct FbxLayer {
    std::string mapping;
    const std::vector<double>* vals = nullptr;
    const std::vector<int64_t>* idx = nullptr;
};

static FbxLayer fbx_layer(const FNode* geometry, const char* name, const char* data, const char* index) {
    FbxLayer layer;
    const FNode* layerNode = geometry->child(name);
    if (!layerNode)
        return layer;
    if (const FNode* mappingNode = layerNode->child("MappingInformationType"))
        layer.mapping = mappingNode->str(0);
    if (const FNode* dataNode = layerNode->child(data))
        if (!dataNode->props.empty())
            layer.vals = &dataNode->props[0].doubles;
    if (const FNode* referenceNode = layerNode->child("ReferenceInformationType"))
        if (referenceNode->str(0) != "Direct")
            if (const FNode* indexNode = layerNode->child(index))
                if (!indexNode->props.empty())
                    layer.idx = &indexNode->props[0].ints;
    return layer;
}

// By its mapping: per corner, polygon, vertex, or one for all.
static bool fbx_attr(const FbxLayer& layer, size_t corner, size_t vertex, size_t poly, int comps, double* out) {
    if (!layer.vals)
        return false;
    size_t slot = layer.mapping == "ByPolygonVertex" ? corner
                  : layer.mapping == "ByPolygon"     ? poly
                  : layer.mapping == "AllSame"       ? 0
                                                     : vertex;
    if (layer.idx) {
        if (slot >= layer.idx->size() || (*layer.idx)[slot] < 0)
            return false;
        slot = (size_t)(*layer.idx)[slot];
    }
    if (slot * comps + comps > layer.vals->size())
        return false;
    for (int component = 0; component < comps; component++)
        out[component] = (*layer.vals)[slot * comps + component];
    return true;
}

struct FbxMaterialLayer {
    std::string mapping;
    const std::vector<int64_t>* slots = nullptr;
};

static void fbx_add_polygon(FbxFile& file, FbxTarget& target, const std::vector<ImpVert>& poly, size_t polyIndex,
                            const FbxMaterialLayer& materials, const std::vector<int64_t>& mats) {
    const std::vector<int64_t>* materialSlots = materials.slots;
    int64_t slot = materialSlots && !materialSlots->empty()
                       ? (materials.mapping == "AllSame"      ? (*materialSlots)[0]
                          : polyIndex < materialSlots->size() ? (*materialSlots)[polyIndex]
                                                              : 0)
                       : 0;
    int64_t matId = slot >= 0 && (size_t)slot < mats.size() ? mats[(size_t)slot] : 0;
    size_t surfaceIndex = fbx_surface(file, target, matId);
    ImpBuilder& builder = imp_builder(target.builders, target.sc->surf, surfaceIndex);
    for (size_t fan = 1; fan + 1 < poly.size(); fan++) {
        builder.corner(poly[0]);
        builder.corner(poly[fan]);
        builder.corner(poly[fan + 1]);
    }
}

// For the surfaces that have a zero normal (some corners had none).
static void fbx_fill_normals(ImpScene& sc) {
    for (auto& meshSurface : sc.surf) {
        bool zero = false;
        for (auto& vertex : meshSurface.vertices)
            if (vertex.normal[0] == 0 && vertex.normal[1] == 0 && vertex.normal[2] == 0) {
                zero = true;
                break;
            }
        if (zero)
            imp_normals(meshSurface);
    }
}

// mid: the model whose material list applies.
static void fbx_emit_geo(FbxFile& file, int64_t mid, int64_t gid, const M4d& transform, FbxTarget& target) {
    const FNode* geometry = file.geo[gid];
    const FNode* vertices = geometry->child("Vertices");
    const FNode* polygonIndex = geometry->child("PolygonVertexIndex");
    if (!vertices || !polygonIndex || vertices->props.empty() || polygonIndex->props.empty())
        return;
    const std::vector<double>& positions = vertices->props[0].doubles;
    // Corners of all polygons; the last corner of each polygon is stored as ~index (negative).
    const std::vector<int64_t>& corners = polygonIndex->props[0].ints;
    file.meshes++;
    FbxLayer normalLayer = fbx_layer(geometry, "LayerElementNormal", "Normals", "NormalsIndex");
    FbxLayer uvLayer = fbx_layer(geometry, "LayerElementUV", "UV", "UVIndex");
    FbxMaterialLayer materials;
    if (const FNode* layerNode = geometry->child("LayerElementMaterial")) {
        if (const FNode* mappingNode = layerNode->child("MappingInformationType"))
            materials.mapping = mappingNode->str(0);
        if (const FNode* dataNode = layerNode->child("Materials"))
            if (!dataNode->props.empty())
                materials.slots = &dataNode->props[0].ints;
    }
    const std::vector<int64_t>& mats = file.matsOf[mid];
    bool missingN = false;
    std::vector<ImpVert> poly;
    size_t polyIndex = 0;
    for (size_t corner = 0; corner < corners.size(); corner++) {
        int64_t raw = corners[corner];
        bool endPoly = raw < 0;
        size_t vertexIndex = (size_t)(endPoly ? ~raw : raw);
        if (vertexIndex * 3 + 2 >= positions.size()) {
            if (endPoly) {
                poly.clear();
                polyIndex++;
            }
            continue;
        }
        ImpVert vertex{};
        transform.point(&positions[vertexIndex * 3], vertex.position);
        double normal[3];
        double uv[2];
        if (fbx_attr(normalLayer, corner, vertexIndex, polyIndex, 3, normal))
            transform.normal(normal, vertex.normal);
        else
            missingN = true;
        if (fbx_attr(uvLayer, corner, vertexIndex, polyIndex, 2, uv)) {
            vertex.uv[0] = (float)uv[0];
            vertex.uv[1] = (float)(1 - uv[1]);
        }
        poly.push_back(vertex);
        if (!endPoly)
            continue;
        fbx_add_polygon(file, target, poly, polyIndex, materials, mats);
        poly.clear();
        polyIndex++;
    }
    if (missingN)
        fbx_fill_normals(*target.sc);
}

// Up to the first zero byte, without the "Model::" prefix.
static std::string fbx_model_name(std::string name) {
    size_t zero = name.find('\0');
    if (zero != std::string::npos)
        name = name.substr(0, zero);
    if (name.rfind("Model::", 0) == 0)
        name = name.substr(7);
    return name;
}

// Each model's geometries: baked into one model, or (scene) one mesh per geometry + materials, placed per model.
// axis turns the file's unit and up axis into metres, y up; axisBack undoes it for the placements.
static void fbx_place_models(FbxFile& file, ImpScene& sc, const M4d& axis, const M4d& axisBack) {
    SceneDoc* scene = file.scene;
    FbxTarget merged{&sc};
    std::map<std::string, size_t> meshOf;
    std::vector<std::unique_ptr<FbxTarget>> targets;
    for (auto& [mid, mnode] : file.model)
        for (int64_t gid : file.geoOf[mid]) {
            // The geometric transform applies to the geometry only, not to child models.
            double geoTranslation[3] = {0, 0, 0};
            double geoRotation[3] = {0, 0, 0};
            double geoScaling[3] = {1, 1, 1};
            fbx_prop70(mnode, "GeometricTranslation", geoTranslation, 3);
            fbx_prop70(mnode, "GeometricRotation", geoRotation, 3);
            fbx_prop70(mnode, "GeometricScaling", geoScaling, 3);
            M4d placed = fbx_world(file, mid, 0) *
                         M4d::translate(geoTranslation[0], geoTranslation[1], geoTranslation[2]) *
                         M4d::euler_xyz_deg(geoRotation[0], geoRotation[1], geoRotation[2]) *
                         M4d::scale(geoScaling[0], geoScaling[1], geoScaling[2]);
            if (!scene) {
                fbx_emit_geo(file, mid, gid, axis * placed, merged);
                continue;
            }
            std::string key = std::to_string(gid);
            for (int64_t mat : file.matsOf[mid])
                key += "|" + std::to_string(mat);
            if (!meshOf.count(key)) {
                meshOf[key] = scene->meshes.size();
                scene->meshes.push_back({});
                scene->meshNames.push_back(fbx_model_name(mnode->str(1)));
                targets.push_back(std::make_unique<FbxTarget>());
                targets.back()->sc = &scene->meshes.back();
                fbx_emit_geo(file, mid, gid, axis, *targets.back());
            }
            scene->inst.push_back({(int)meshOf[key], axis * placed * axisBack, fbx_model_name(mnode->str(1))});
        }
}

// scene == nullptr: every model baked into sc. scene set: one ImpScene per geometry + material list, in metres and
// y up (the file's unit and up axis go into the mesh, not into every placement); every model using it an instance.
void fbx_read(const fs::path& path, ImpScene& sc, SceneDoc* scene) {
    FNode root;
    uint32_t version = 0;
    if (!fbx_load(path, sc, root, version))
        return;
    const FNode* objects = root.child("Objects");
    const FNode* conns = root.child("Connections");
    if (!objects) {
        sc.err = "FBX without an Objects section (version " + std::to_string(version) + ")";
        return;
    }
    FbxFile file;
    file.dir = path.parent_path();
    file.scene = scene;
    // The file's unit (in centimetres) and up axis (0 = x, 1 = y, 2 = z).
    double unit = 1;
    int up = 1;
    double value;
    if (fbx_prop70(root.child("GlobalSettings"), "UnitScaleFactor", &value, 1))
        unit = value;
    if (fbx_prop70(root.child("GlobalSettings"), "UpAxis", &value, 1))
        up = (int)value;
    fbx_index(file, *objects, conns);
    M4d axis = M4d::scale(unit / 100, unit / 100, unit / 100);
    if (up == 2)
        axis = axis * M4d::rot(0, -3.14159265358979323846 / 2);  // z up -> y up
    if (up == 0)
        axis = axis * M4d::rot(2, 3.14159265358979323846 / 2);  // x up -> y up (FrontAxis is not read)
    M4d axisBack = M4d::scale(100 / unit, 100 / unit, 100 / unit);
    if (up == 2)
        axisBack = M4d::rot(0, 3.14159265358979323846 / 2) * axisBack;
    if (up == 0)
        axisBack = M4d::rot(2, -3.14159265358979323846 / 2) * axisBack;
    fbx_place_models(file, sc, axis, axisBack);
    char line[160];
    snprintf(line, sizeof line, "FBX %u: %d meshes, unit %.4g cm, %s up. ", version, file.meshes, unit,
             up == 2 ? "z" : "y");
    sc.note += line;
    if (!file.meshes)
        sc.err = "the FBX has no mesh geometry";
}

void imp_fbx(const fs::path& file, ImpScene& sc) {
    fbx_read(file, sc, nullptr);
}

// Returns a report; ok when written.
std::string imp_run(Editor& editor, Renderer& renderer, const fs::path& file, const std::string& name,
                    const ImpOptions& opt, bool& ok) {
    ImpScene scene;
    std::string ext = file.extension().u8string();
    for (auto& letter : ext)
        letter = (char)tolower((unsigned char)letter);
    ok = false;
    try {
        if (ext == ".obj")
            imp_obj(file, scene);
        else if (ext == ".gltf" || ext == ".glb")
            imp_gltf(file, scene);
        else if (ext == ".fbx")
            imp_fbx(file, scene);
        else
            return "unknown format '" + ext + "': OBJ, glTF / GLB and binary FBX are read";
    } catch (const std::exception& error) {
        return std::string("import failed: ") + error.what();
    }
    if (!scene.err.empty() && scene.surf.empty())
        return "import failed: " + scene.err;
    imp_to_engine(scene);
    return imp_write(editor, renderer, scene, name, opt, ok);
}
