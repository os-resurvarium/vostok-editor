// A model's collision mesh as the game stores it: models/<name>.model/collision/vertices, indices and face_data.
#pragma once
#include "core/common.h"

// faces: per triangle, an index into faceNames.
struct CollisionMesh {
    std::vector<XMFLOAT3> positions;
    std::vector<uint32_t> indices;
    std::vector<uint16_t> faces;
    std::vector<std::string> faceNames;
};

bool parse_collision(const std::vector<uint8_t>& vertexFile, const std::vector<uint8_t>& indexFile,
                     const std::vector<uint8_t>& faceFile, CollisionMesh& mesh);
