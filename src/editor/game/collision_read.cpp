#include "game/collision_read.h"

// Each collision file is a list of chunks: u32 type, u32 size, then the data.
static const uint32_t kVertexChunk = 25, kIndexChunk = 26, kFaceNameChunk = 27, kFaceChunk = 28;

static std::vector<uint8_t> chunk_data(const std::vector<uint8_t>& file, uint32_t wanted) {
    for (size_t at = 0; at + 8 <= file.size();) {
        uint32_t type, size;
        memcpy(&type, &file[at], 4);
        memcpy(&size, &file[at + 4], 4);
        size_t end = std::min(file.size(), at + 8 + (size_t)size);
        if (type == wanted)
            return std::vector<uint8_t>(file.begin() + at + 8, file.begin() + end);
        at = end;
    }
    return {};
}
static std::vector<std::string> face_names(const std::vector<uint8_t>& data) {
    std::vector<std::string> names;
    if (data.size() < 2)
        return names;
    uint16_t count;
    memcpy(&count, data.data(), 2);
    for (size_t at = 2; names.size() < count && at < data.size();) {
        const char* start = (const char*)&data[at];
        size_t length = strnlen(start, data.size() - at);
        names.emplace_back(start, length);
        at += length + 1;
    }
    return names;
}

// The face file may be empty: every triangle then has face 0.
bool parse_collision(const std::vector<uint8_t>& vertexFile, const std::vector<uint8_t>& indexFile,
                     const std::vector<uint8_t>& faceFile, CollisionMesh& mesh) {
    mesh = CollisionMesh{};
    std::vector<uint8_t> vertices = chunk_data(vertexFile, kVertexChunk);
    std::vector<uint8_t> indices = chunk_data(indexFile, kIndexChunk);
    mesh.positions.resize(vertices.size() / 12);
    if (!mesh.positions.empty())
        memcpy(mesh.positions.data(), vertices.data(), mesh.positions.size() * 12);
    mesh.indices.resize(indices.size() / 12 * 3);  // whole triangles only
    if (!mesh.indices.empty())
        memcpy(mesh.indices.data(), indices.data(), mesh.indices.size() * 4);
    bool valid = !mesh.positions.empty() && !mesh.indices.empty();
    for (uint32_t index : mesh.indices)
        valid &= index < mesh.positions.size();
    if (!valid) {
        mesh = CollisionMesh{};
        return false;
    }
    std::vector<uint8_t> faces = chunk_data(faceFile, kFaceChunk);
    mesh.faceNames = face_names(chunk_data(faceFile, kFaceNameChunk));
    mesh.faces.assign(mesh.indices.size() / 3, 0);
    if (faces.size() >= 2)
        memcpy(mesh.faces.data(), faces.data(), std::min(faces.size() / 2, mesh.faces.size()) * 2);
    for (uint16_t& face : mesh.faces)
        if (face >= mesh.faceNames.size())
            face = 0;  // a face without a name counts as the first
    return true;
}
