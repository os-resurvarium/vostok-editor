#include "core/common.h"
#include "core/nodes.h"
#include "game/imported_model.h"
#include "game/model_read.h"
#include "game/model_write.h"
#include "render/models.h"
#include "render/textures.h"
#include "test.h"
#include "test_nodes.h"

namespace {
bool parse(const std::string& text, JVal& value) {
    const char* cursor = text.c_str();
    return json_parse(cursor, cursor + text.size(), value);
}
using test::field;
using test::vector_field;
// A 4 x 4 block of BGRA pixels: red and black quarters (as the DXT1 fixture's first block), alpha 255 / 0 by half.
void quarters_block(uint8_t pixels[16][4]) {
    for (int texel = 0; texel < 16; texel++) {
        bool black = (texel / 4 < 2) != (texel % 4 < 2);
        uint8_t colour[4] = {0, 0, (uint8_t)(black ? 0 : 255), (uint8_t)(texel < 8 ? 255 : 0)};
        memcpy(pixels[texel], colour, 4);
    }
}
}  // namespace

TEST(json_values_and_nesting) {
    JVal root;
    CHECK(parse(R"( {"name": "crate \"A\"\n", "n": -1.5e2, "list": [1, true, false, null, {}], "u": "\u00e9\u4e2d"} )",
                root));
    CHECK_EQ(root.type, JVal::OBJ);
    CHECK_EQ(root["name"].text, std::string("crate \"A\"\n"));
    CHECK_EQ(root["n"].as_double(), -150.0);
    CHECK_EQ(root["n"].as_int(), -150);
    CHECK_EQ(root["list"].items.size(), 5u);
    CHECK_EQ(root["list"][1].type, JVal::BOOL);
    CHECK_EQ(root["list"][1].number, 1.0);
    CHECK_EQ(root["list"][2].number, 0.0);
    CHECK_EQ(root["list"][3].type, JVal::NUL);
    CHECK_EQ(root["list"][4].type, JVal::OBJ);
    CHECK_EQ(root["u"].text, std::string("\xC3\xA9\xE4\xB8\xAD"));  // \u escapes become UTF-8
    CHECK_EQ(root["missing"].type, JVal::NUL);
    CHECK_EQ(root["list"][9].type, JVal::NUL);
    CHECK_EQ(root["list"][-1].type, JVal::NUL);
    CHECK_EQ(root["name"].as_int(7), 7);
    CHECK(root.has("n"));
    CHECK(!root.has("N"));
}

TEST(json_rejects_bad_text) {
    JVal value;
    CHECK(!parse("", value));
    CHECK(!parse("{\"a\" 1}", value));
    CHECK(!parse("{\"a\": 1,}", value));
    CHECK(!parse("[1, 2", value));
    CHECK(!parse("\"open", value));
    CHECK(!parse("{1: 2}", value));
    CHECK(!parse("nonsense", value));
    CHECK(!parse(std::string(300, '['), value));  // deeper than the parser allows
    CHECK(parse(std::string(100, '[') + std::string(100, ']'), value));
}

TEST(object_fields_read_and_write) {
    bc::Node object = field("", bc::TABLE);
    bc::Node flag = field("enabled", bc::BOOL);
    flag.val = 1;
    bc::Node count = field("count", bc::INT);
    count.val = 5;
    bc::Node name = field("name", bc::STRING);
    name.set_text("tree");
    object.kids = {flag, count, name, vector_field("position", {1, 2, 3})};
    CHECK_EQ(getf(&object, "enabled", -1), 1.f);
    CHECK_EQ(getf(&object, "count", -1), 5.f);
    CHECK_EQ(getf(&object, "name", -1), -1.f);
    CHECK_EQ(getf(&object, "missing", -1), -1.f);
    CHECK_EQ(getf(nullptr, "count", -1), -1.f);
    CHECK_EQ(gets(&object, "name"), std::string("tree"));
    CHECK_EQ(gets(&object, "count"), std::string());
    float position[4] = {0, 0, 0, 9};
    CHECK(getv(&object, "position", position));
    CHECK_EQ(position[2], 3.f);
    CHECK(!getv(&object, "position", position, 4));  // too short
    CHECK_EQ(position[3], 9.f);
    const float moved[3] = {4, 5, 6};
    setv(&object, "position", moved);
    setv(&object, "missing", moved);
    CHECK(getv(&object, "position", position));
    CHECK_EQ(position[0], 4.f);
    CHECK(object.child("missing") == nullptr);
    float colour[3] = {0.5f, -1, 1};
    gamma3(colour);
    CHECK_NEAR(colour[0], pow(0.5, 2.2), 1e-6);
    CHECK_EQ(colour[1], 0.f);
    CHECK_EQ(colour[2], 1.f);
}

TEST(rotations_round_trip_and_world_matrix) {
    const float cases[][3] = {{0, 0, 0}, {0.3f, -0.4f, 1.2f}, {-1.0f, 1.1f, -2.5f}, {2.0f, 0.2f, 0.1f}};
    for (const auto& angles : cases) {
        float back[3];
        euler_of(rotation_of(angles), back);
        XMMATRIX again = rotation_of(back);
        XMMATRIX first = rotation_of(angles);
        for (int row = 0; row < 3; row++)
            CHECK(XMVector3NearEqual(again.r[row], first.r[row], XMVectorReplicate(1e-5f)));
    }
    bc::Node object = field("", bc::TABLE);
    object.kids = {vector_field("position", {1, 2, 3}), vector_field("scale", {2, 2, 2}),
                   vector_field("rotation", {0, XM_PIDIV2, 0})};
    XMFLOAT3 point;
    XMStoreFloat3(&point, XMVector3TransformCoord(XMVectorSet(1, 0, 0, 1), world_of(&object)));
    // Scaled to 2 m, turned a quarter about y (the game's sign: Ry(-y)), then moved.
    CHECK_NEAR(point.x, 1, 1e-5);
    CHECK_NEAR(point.y, 2, 1e-5);
    CHECK_NEAR(point.z, 5, 1e-5);
}

TEST(directions_pack_into_one_float) {
    const float directions[][3] = {{1, 0, 0}, {0, -1, 0}, {0.6f, 0, 0.8f}, {-0.48f, 0.6f, -0.64f}};
    for (const auto& direction : directions) {
        float packed = pack_dir(direction);
        CHECK(packed >= 0 && packed < 1);
        float back[3];
        unpack_dir(packed, back);
        for (int axis = 0; axis < 3; axis++)
            CHECK_NEAR(back[axis], direction[axis], 0.02);
    }
}

TEST(pictures_resize_by_box_filter) {
    Img image;
    image.width = 4;
    image.height = 2;
    for (int pixel = 0; pixel < 8; pixel++)
        for (int channel = 0; channel < 4; channel++)
            image.pixels.push_back((uint8_t)(pixel % 4 < 2 ? 0 : 200));
    img_resize(image, 2, 1);  // each output pixel averages a 2 x 2 square
    CHECK_EQ(image.width, 2);
    CHECK_EQ(image.pixels.size(), 8u);
    CHECK_EQ(image.pixels[0], 0);
    CHECK_EQ(image.pixels[4], 200);
    img_resize(image, 4, 2);  // up: nearest pixel
    CHECK_EQ(image.pixels[3 * 4], 200);
    CHECK_EQ(image.pixels[4 * 4], 0);
}

TEST(dxt_blocks_and_dds_layout) {
    uint8_t pixels[16][4];
    quarters_block(pixels);
    uint8_t colour[8];
    bc1_block(pixels, colour);
    // The DXT1 fixture's first block: red 0xF800, black 0, red pixels index 0, black index 1.
    std::vector<uint8_t> fixture = test::read_file(test::fixture("game/resources.01.db"));
    const uint8_t expected[8] = {0x00, 0xF8, 0x00, 0x00, 0x50, 0x50, 0x05, 0x05};
    CHECK(!memcmp(colour, expected, 8));
    CHECK(std::search(fixture.begin(), fixture.end(), expected, expected + 8) != fixture.end());
    uint8_t alpha[8];
    bc3_alpha(pixels, alpha);
    CHECK_EQ(alpha[0], 255);
    CHECK_EQ(alpha[1], 0);
    // A 16 x 16 picture: three mips (16, 8, 4 pixels: 16 + 4 + 1 blocks), the closing byte, the size in the header.
    Img image;
    image.width = 16;
    image.height = 16;
    image.pixels.assign(16 * 16 * 4, 128);
    std::vector<uint8_t> dxt1 = dds_encode(image, false);
    CHECK_EQ(dxt1.size(), 128u + 21 * 8 + 1);
    CHECK_EQ(rd32(dxt1, 28), 3u);
    CHECK_EQ(rd32(dxt1, 20), 21u * 8 + 1);
    CHECK_EQ(dxt1.back(), 1);
    std::vector<uint8_t> dxt5 = dds_encode(image, true);
    CHECK_EQ(dxt5.size(), 128u + 21 * 16 + 1);
    CHECK(!memcmp(&dxt5[84], "DXT5", 4));
}
