#include "core/common.h"
#include "test.h"

namespace {
// The fixture written by tests/fixtures/make_fixtures.py (tools/binconfig.py's writer).
bc::Node sample() {
    return bc::load(test::read_file(test::fixture("sample.binconfig")));
}
bc::Node named(const std::string& name, uint8_t type) {
    bc::Node node;
    node.name = name;
    node.type = type;
    return node;
}
bool same_tree(const bc::Node& left, const bc::Node& right) {
    if (left.name != right.name || left.type != right.type || left.kids.size() != right.kids.size())
        return false;
    if (left.refdata() ? left.data != right.data : !left.container() && left.val != right.val)
        return false;
    for (size_t index = 0; index < left.kids.size(); index++)
        if (!same_tree(left.kids[index], right.kids[index]))
            return false;
    return true;
}
}  // namespace

TEST(binconfig_reads_every_kind) {
    bc::Node root = sample();
    CHECK_EQ(root.get("flag")->kind(), bc::BOOL);
    CHECK_EQ(root.get("flag")->val, 1u);
    CHECK_EQ(root.get("count")->as_int(), 42);
    CHECK_EQ(root.get("negative")->as_int(), -7);
    CHECK_EQ(root.get("negative")->as_float(), -7.f);
    CHECK_EQ(root.get("ratio")->as_float(), 0.25f);
    CHECK_EQ(root.get("title")->text(), std::string("Zone \xE2\x84\x96 5"));
    CHECK_EQ(root.get("empty")->text(), std::string());
    CHECK_EQ(root.get("uv")->float_count(), 2);
    CHECK_EQ(root.get("uv")->floats()[1], -1.5f);
    CHECK_EQ(root.get("position")->kind(), bc::F3);
    CHECK_EQ(root.get("position")->floats()[2], 3.f);
    CHECK_EQ(root.get("colour")->float_count(), 4);
    CHECK_EQ(root.get("nested.inner.count")->as_int(), 3);
    CHECK(root.get("nested.empty_table")->kids.empty());
    CHECK_EQ(root.get("items.1.name")->text(), std::string("second"));
    CHECK_EQ(root.get("numbers.2")->as_int(), 3);
    CHECK_EQ(root.get("empty_array")->kind(), bc::ARRAY);
    CHECK(root.get("empty_array")->kids.empty());
    CHECK_EQ(root.get("count")->text(), std::string());
    CHECK_EQ(root.get("flag")->as_float(), 1.f);
}

TEST(binconfig_writes_what_the_python_tools_write) {
    std::vector<uint8_t> bytes = test::read_file(test::fixture("sample.binconfig"));
    CHECK(!bytes.empty());
    CHECK(bc::dump(bc::load(bytes)) == bytes);
}

TEST(binconfig_round_trips_a_tree_made_in_code) {
    bc::Node root;
    root.type = bc::TABLE;
    bc::Node title = named("title", bc::STRING);
    title.set_text("hello");
    bc::Node speed = named("speed", bc::INT);
    speed.set_float(2.5f);  // an int becomes a float
    bc::Node count = named("count", bc::INT);
    count.val = (uint32_t)-3;
    bc::Node point = named("point", bc::F3);
    point.data.resize(12);
    point.floats()[0] = 1;
    point.floats()[1] = -2;
    point.floats()[2] = 0.5f;
    bc::Node list = named("list", bc::ARRAY);
    for (int index = 0; index < 3; index++) {
        bc::Node entry = named("", bc::STRING);
        entry.set_text("entry " + std::to_string(index));
        list.kids.push_back(entry);
    }
    root.kids = {title, speed, count, point, list};
    bc::Node again = bc::load(bc::dump(root));
    // Tables come back sorted by name hash (as shipped files are), values unchanged.
    CHECK_EQ(again.kids.size(), root.kids.size());
    for (size_t index = 1; index < again.kids.size(); index++)
        CHECK(bc::name_hash(again.kids[index - 1].name) <= bc::name_hash(again.kids[index].name));
    for (const bc::Node& kid : root.kids)
        CHECK(again.child(kid.name) && same_tree(*again.child(kid.name), kid));
    CHECK_EQ(again.get("speed")->as_float(), 2.5f);
    CHECK_EQ(again.get("count")->as_int(), -3);
    CHECK_EQ(again.get("list.2")->text(), std::string("entry 2"));
    CHECK(bc::dump(again) == bc::dump(root));
}

TEST(binconfig_name_hash_is_crc16) {
    CHECK_EQ(bc::name_hash("a"), 0xE8C10000u);  // CRC-16/ARC("a") = 0xE8C1
    CHECK_EQ(bc::name_hash("position"), 0xD8A80000u);
    CHECK_EQ(bc::name_hash(""), 0u);
}

TEST(binconfig_get_on_bad_paths) {
    bc::Node root = sample();
    CHECK(root.get("missing") == nullptr);
    CHECK(root.get("nested.missing") == nullptr);
    CHECK(root.get("nested.inner.count.deeper") == nullptr);
    CHECK(root.get("items.2") == nullptr);
    CHECK(root.get("items.-1") == nullptr);
    CHECK(root.get("items.x") == nullptr);
    CHECK(root.get("items.1x") == nullptr);
    CHECK(root.get("items.") == nullptr);
    CHECK(root.get("items..name") == nullptr);
    const bc::Node& constant = root;
    CHECK(constant.get("items.0.name") != nullptr);
    CHECK(constant.child("nope") == nullptr);
}

TEST(binconfig_rejects_damaged_files) {
    std::vector<uint8_t> bytes = test::read_file(test::fixture("sample.binconfig"));
    auto throws = [](const std::vector<uint8_t>& file) {
        try {
            bc::load(file);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(throws({}));
    CHECK(throws(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 12)));  // shorter than the root node
    std::vector<uint8_t> wrongMagic = bytes;
    wrongMagic[8] ^= 1;
    CHECK(throws(wrongMagic));
    CHECK(throws(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 40)));  // children past the end
    std::vector<uint8_t> farChildren = bytes;
    uint32_t farOffset = 0x7FFFFFF0;
    memcpy(farChildren.data(), &farOffset, 4);  // the root's children offset
    CHECK(throws(farChildren));
}

TEST(binconfig_refuses_a_container_too_large) {
    bc::Node root;
    root.type = bc::ARRAY;
    root.kids.resize(65536, named("", bc::INT));
    bool threw = false;
    try {
        bc::dump(root);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(binconfig_copies_environment_values_into_key_frames) {
    // environment { game_object_type, fog_density, sky_clouds_texture, effect { key_frames [ {properties {}} ] } }
    bc::Node environment = named("env", bc::TABLE);
    bc::Node type = named("game_object_type", bc::STRING);
    type.set_text("environment");
    bc::Node fog = named("fog_density", bc::FLOAT);
    fog.set_float(0.75f);
    bc::Node clouds = named("sky_clouds_texture", bc::STRING);
    clouds.set_text("sky/clouds_02");
    bc::Node frame = named("", bc::TABLE);
    frame.kids.push_back(named("properties", bc::TABLE));
    bc::Node frames = named("key_frames", bc::ARRAY);
    frames.kids = {frame, frame};
    bc::Node effect = named("effect", bc::TABLE);
    effect.kids.push_back(frames);
    environment.kids = {type, fog, clouds, effect};
    bc::Node root = named("", bc::TABLE);
    root.kids.push_back(named("objects", bc::ARRAY));
    root.kids[0].kids.push_back(environment);

    bc::sync_env_keyframes(root);
    bc::Node* synced = root.get("objects.0");
    for (int index = 0; index < 2; index++) {
        std::string properties = "effect.key_frames." + std::to_string(index) + ".properties";
        CHECK_EQ(synced->get(properties + ".fog_density")->as_float(), 0.75f);
        CHECK_EQ(synced->get(properties + ".sky_clouds_texture")->text(), std::string("sky/clouds_02"));
        CHECK(synced->get(properties + ".effect") == nullptr);  // only frames with their own effect get textures
    }
    CHECK_EQ(synced->get("effect.sky_clouds_texture")->text(), std::string("sky/clouds_02"));
    CHECK(synced->get("effect.fog_density") == nullptr);
}
