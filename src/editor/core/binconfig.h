// The game's binary config tree (client_project, .material, model settings); port of tools/binconfig.py.
// A node is 16 bytes: u32 value | u8 extra | u8 type | u16 count | u32 name offset | u32 name hash. Containers: value =
// offset of `count` children; strings: value = offset, count = length with the NUL; float2/3/4: value = offset,
// count = bytes. The root node sits at offset 0; its name offset and hash fields hold the magic numbers.
#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bc {
// The high nibble of the type byte.
enum : uint8_t {
    BOOL = 0x00,
    INT = 0x10,
    FLOAT = 0x20,
    TABLE = 0x30,
    ARRAY = 0x40,
    STRING = 0x50,
    F2 = 0x60,
    F3 = 0x70,
    F4 = 0x80
};
// At bytes 8..15 of every binary config.
constexpr uint32_t MAGIC0 = 0xcd276319, MAGIC1 = 0xd993b427;

inline uint32_t name_hash(const std::string& name) {
    uint32_t crc = 0;
    for (unsigned char byte : name) {
        crc ^= byte;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    return crc << 16;
}

struct Node {
    std::string name;
    uint32_t hash = 0, val = 0;
    uint8_t type = 0, extra = 0;
    uint16_t count = 0;
    std::vector<uint8_t> data;  // strings (with NUL) and float vectors
    std::vector<Node> kids;     // tables and arrays

    uint8_t kind() const {
        return type & 0xF0;
    }
    bool container() const {
        return kind() == TABLE || kind() == ARRAY;
    }
    // Strings and float vectors: the value is an offset to bytes stored elsewhere.
    bool refdata() const {
        return kind() >= STRING && kind() <= F4;
    }
    bool vec() const {
        return kind() >= F2 && kind() <= F4;
    }
    int float_count() const {
        return (int)(data.size() / 4);
    }
    float* floats() {
        return reinterpret_cast<float*>(data.data());
    }
    const float* floats() const {
        return reinterpret_cast<const float*>(data.data());
    }

    Node* child(std::string_view childName) {
        for (auto& kid : kids)
            if (kid.name == childName)
                return &kid;
        return nullptr;
    }
    const Node* child(std::string_view childName) const {
        for (auto& kid : kids)
            if (kid.name == childName)
                return &kid;
        return nullptr;
    }
    // A dotted path ("effect.key_frames.0.properties"); numbers index arrays.
    Node* get(const std::string& path) {
        Node* node = this;
        size_t partStart = 0;
        while (node && partStart <= path.size()) {
            size_t partEnd = path.find('.', partStart);
            if (partEnd == std::string::npos)
                partEnd = path.size();
            std::string part = path.substr(partStart, partEnd - partStart);
            if (node->kind() == ARRAY) {
                size_t index = 0;
                auto [numberEnd, error] = std::from_chars(part.data(), part.data() + part.size(), index);
                if (error != std::errc() || numberEnd != part.data() + part.size())
                    return nullptr;
                node = index < node->kids.size() ? &node->kids[index] : nullptr;
            } else
                node = node->child(part);
            partStart = partEnd + 1;
        }
        return node;
    }
    const Node* get(const std::string& path) const {
        return const_cast<Node*>(this)->get(path);
    }
    std::string text() const {
        if (kind() != STRING)
            return {};
        return std::string(reinterpret_cast<const char*>(data.data()),
                           strnlen(reinterpret_cast<const char*>(data.data()), data.size()));
    }
    void set_text(const std::string& newText) {
        data.assign(newText.begin(), newText.end());
        data.push_back(0);
        count = (uint16_t)data.size();
    }
    float as_float() const {
        if (kind() == FLOAT) {
            float number;
            memcpy(&number, &val, 4);
            return number;
        }
        if (kind() == INT)
            return (float)(int32_t)val;
        return (float)val;
    }
    void set_float(float number) {
        memcpy(&val, &number, 4);
        type = FLOAT;
        extra = 0;
    }
    int as_int() const {
        return (int32_t)val;
    }
    // The game's files mark a negative int with type 0x1f and extra 255 (the sign bits of a wider number).
    void set_int(int number) {
        val = (uint32_t)number;
        type = number < 0 ? INT | 0x0F : INT;
        extra = number < 0 ? 0xFF : 0;
        data.clear();
    }
};

namespace detail {
inline Node parse(const uint8_t* fileBytes, size_t fileSize, uint32_t offset, bool root, int depth) {
    if (depth > 64 || offset + 16 > fileSize)
        throw std::runtime_error("binconfig: node out of range");

    Node node;
    uint32_t val, name_off, hash;
    memcpy(&val, fileBytes + offset, 4);
    memcpy(&name_off, fileBytes + offset + 8, 4);
    memcpy(&hash, fileBytes + offset + 12, 4);
    node.extra = fileBytes[offset + 4];
    node.type = fileBytes[offset + 5];
    memcpy(&node.count, fileBytes + offset + 6, 2);
    node.val = val;

    // The root's name fields hold the magic numbers.
    if (!root) {
        node.hash = hash;
        if (name_off) {
            if (name_off >= fileSize)
                throw std::runtime_error("binconfig: name out of range");
            node.name.assign(reinterpret_cast<const char*>(fileBytes + name_off),
                             strnlen(reinterpret_cast<const char*>(fileBytes + name_off), fileSize - name_off));
        }
    }

    if (node.container()) {
        node.kids.reserve(node.count);
        for (uint32_t kidIndex = 0; kidIndex < node.count; kidIndex++)
            node.kids.push_back(parse(fileBytes, fileSize, val + 16 * kidIndex, false, depth + 1));
    } else if (node.refdata()) {
        if ((size_t)val + node.count > fileSize)
            throw std::runtime_error("binconfig: data out of range");
        node.data.assign(fileBytes + val, fileBytes + val + node.count);
    }
    return node;
}
inline void put32(std::vector<uint8_t>& buffer, size_t at, uint32_t value) {
    memcpy(buffer.data() + at, &value, 4);
}
}  // namespace detail

inline Node load(const std::vector<uint8_t>& fileBytes) {
    uint32_t magic0 = 0, magic1 = 0;
    if (fileBytes.size() < 16)
        throw std::runtime_error("binconfig: too short");
    memcpy(&magic0, fileBytes.data() + 8, 4);
    memcpy(&magic1, fileBytes.data() + 12, 4);
    if (magic0 != MAGIC0 || magic1 != MAGIC1)
        throw std::runtime_error("not a binary config");
    return detail::parse(fileBytes.data(), fileBytes.size(), 0, true, 0);
}

// Copies each environment's top-level values into its key frames (whole tree): the game plays the key frames, and
// every shipped environment keeps the two equal.
inline void sync_env_keyframes(Node& node) {
    if (!node.container())
        return;

    Node* objectType = node.kind() == TABLE ? node.child("game_object_type") : nullptr;
    Node* effect = objectType && objectType->text() == "environment" ? node.child("effect") : nullptr;
    Node* keyFrames = effect && effect->kind() == TABLE ? effect->child("key_frames") : nullptr;
    if (!keyFrames) {
        for (auto& kid : node.kids)
            sync_env_keyframes(kid);
        return;
    }

    auto put = [](Node& table, const Node& value) {
        if (Node* existing = table.child(value.name)) {
            Node copy = value;
            *existing = copy;
        } else {
            Node copy = value;
            table.kids.push_back(copy);
        }
    };
    // Only the texture names shipped effects carry (0.47 environments have more *_texture keys that stay top-level).
    auto texture = [](const Node& value) {
        return value.kind() == STRING && (value.name == "stratosphere_texture" || value.name == "sky_clouds_texture" ||
                                          value.name == "color_grading_texture");
    };

    // Copy the top-level values: put() may reallocate the children we would otherwise iterate.
    std::vector<Node> top;
    for (auto& kid : node.kids)
        if (kid.name != "full_name" && kid.name != "guid_path" && kid.name != "effect")
            top.push_back(kid);
    for (auto& value : top)
        if (texture(value))
            put(*effect, value);

    // Look the key frames up again: put() above may have moved the effect's children.
    Node* frameList = node.get("effect.key_frames");
    if (!frameList)
        return;
    size_t frames = frameList->kids.size();
    for (size_t frame = 0; frame < frames; frame++) {
        Node* props = node.get("effect.key_frames." + std::to_string(frame) + ".properties");
        if (!props || props->kind() != TABLE)
            continue;
        for (auto& value : top)
            put(*props, value);
        for (auto& value : top)
            if (texture(value))
                if (Node* frameEffect = node.get("effect.key_frames." + std::to_string(frame) + ".properties.effect"))
                    put(*frameEffect, value);
    }
}

inline std::vector<uint8_t> dump(const Node& root) {
    struct Item {
        const Node* node;
        size_t at;    // where the node's record goes
        int64_t ref;  // container: offset of its children; string / vector: offset of its bytes within `data`
    };
    std::vector<uint8_t> nodes(16), data, blob;
    std::vector<Item> order{{&root, 0, 0}};
    std::unordered_map<std::string, uint32_t> names;
    std::vector<const std::string*> name_order;

    // Lay out the nodes breadth first, so the children of a container stay contiguous; collect data and names.
    for (size_t itemIndex = 0; itemIndex < order.size(); itemIndex++) {
        const Node* node = order[itemIndex].node;
        if (node->container()) {
            size_t base = nodes.size();
            order[itemIndex].ref = (int64_t)base;
            nodes.resize(base + 16 * node->kids.size());
            // Shipped files keep a table's children sorted by name hash (so the engine can search them): keep that
            // for keys the editor added.
            std::vector<const Node*> kids;
            for (auto& kid : node->kids)
                kids.push_back(&kid);
            if (node->kind() == TABLE)
                std::stable_sort(kids.begin(), kids.end(), [](const Node* left, const Node* right) {
                    return name_hash(left->name) < name_hash(right->name);
                });
            for (size_t kidIndex = 0; kidIndex < kids.size(); kidIndex++)
                order.push_back({kids[kidIndex], base + 16 * kidIndex, 0});
        } else if (node->refdata()) {
            while (data.size() % 4)
                data.push_back(0);
            order[itemIndex].ref = (int64_t)data.size();
            data.insert(data.end(), node->data.begin(), node->data.end());
        }
        if (!node->name.empty()) {
            auto it = names.emplace(node->name, 0);
            if (it.second)
                name_order.push_back(&it.first->first);
        }
    }

    size_t data_base = nodes.size();
    for (auto* name : name_order) {
        names[*name] = (uint32_t)(data_base + data.size() + blob.size());
        blob.insert(blob.end(), name->begin(), name->end());
        blob.push_back(0);
    }

    for (auto& item : order) {
        const Node* node = item.node;
        uint32_t value, count;
        if (node->container()) {
            value = (uint32_t)item.ref;
            count = (uint32_t)node->kids.size();
        } else if (node->refdata()) {
            value = (uint32_t)(data_base + item.ref);
            count = (uint32_t)node->data.size();
        } else {
            value = node->val;
            count = node->count;
        }
        if (count > 0xFFFF)
            throw std::runtime_error("binconfig: container too large");
        detail::put32(nodes, item.at, value);
        nodes[item.at + 4] = node->extra;
        nodes[item.at + 5] = node->type;
        uint16_t count16 = (uint16_t)count;
        memcpy(nodes.data() + item.at + 6, &count16, 2);
        if (item.at == 0) {
            detail::put32(nodes, 8, MAGIC0);
            detail::put32(nodes, 12, MAGIC1);
        } else {
            detail::put32(nodes, item.at + 8, node->name.empty() ? 0 : names[node->name]);
            detail::put32(nodes, item.at + 12, node->name.empty() ? node->hash : name_hash(node->name));
        }
    }
    nodes.insert(nodes.end(), data.begin(), data.end());
    nodes.insert(nodes.end(), blob.begin(), blob.end());
    return nodes;
}
}  // namespace bc
