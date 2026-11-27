#include "browser/prefab_library.h"
#include "core/nodes.h"
#include "game/model_read.h"
#include "project/editor_data.h"
#include "project/prefab_format.h"
#include "project/prefab_links.h"
#include "project/project.h"
#include "test.h"
#include "test_nodes.h"

using test::array;
using test::field;
using test::int_field;
using test::table;
using test::text_field;
using test::vector_field;

namespace {
bc::Node placed(const std::string& model, XMFLOAT3 at, float yaw = 0, float scale = 1) {
    return table("", {text_field("model_name", model), vector_field("position", {at.x, at.y, at.z}),
                      vector_field("rotation", {0, yaw, 0}), vector_field("scale", {scale, scale, scale})});
}
// A prefab of two meshes (the first with both collision kinds) and a light, about its pivot.
Prefab two_meshes_and_a_light() {
    Prefab prefab;
    prefab.revision = 3;
    prefab.author = "tests";
    prefab.description = "a \"quoted\" text\nover two lines";
    prefab.tags = {"village", "with space"};
    prefab.objects.push_back({"1", L_VISUAL, {true, true}, placed("props/box", {1, 0, 2})});
    prefab.objects.push_back({"2", L_VISUAL, {}, placed("props/barrel", {-2, 0, 0.5f}, 0.5f)});
    bc::Node light = placed("", {0, 3, 0});
    light.kids.push_back(text_field("game_object_type", "light"));
    prefab.objects.push_back({"3", L_CLIENT, {}, light});
    return prefab;
}
// A project with a collision entry of each kind to copy (the map's own collision entries, as the place tool uses).
Project project_with_collision_templates() {
    Project project;
    project.loaded = true;
    bc::Node collision = placed("resources/models/props/old.model/collision", {0, 0, 0});
    collision.kids.push_back(int_field("cmask", 16));
    bc::Node walker = placed("resources/models/props/old.model/walker_collision", {0, 0, 0});
    project.root = table("", {array("render_visuals", {}), array("collision_objects", {collision, walker}),
                              array("client_objects", {})});
    return project;
}
// Every model has both collision kinds (what expand_prefab asks the game files).
CollisionKinds both_kinds(const std::string&) {
    return {true, true};
}
// True when two transforms are equal within a tolerance (rotations as matrices).
bool near_transform(const ObjectTransform& first, const ObjectTransform& second) {
    XMFLOAT4X4 firstTurn, secondTurn;
    XMStoreFloat4x4(&firstTurn, rotation_of(first.rotation));
    XMStoreFloat4x4(&secondTurn, rotation_of(second.rotation));
    for (int axis = 0; axis < 3; axis++)
        if (fabsf(first.position[axis] - second.position[axis]) > 1e-4f ||
            fabsf(first.scale[axis] - second.scale[axis]) > 1e-5f)
            return false;
    for (int row = 0; row < 3; row++)
        for (int column = 0; column < 3; column++)
            if (fabsf(firstTurn.m[row][column] - secondTurn.m[row][column]) > 1e-5f)
                return false;
    return true;
}
// The copy objects of placed objects as if they stood in a map's lists (each list counted from 0).
std::vector<CopyObject> as_copy(const std::vector<PlacedObject>& objects) {
    std::vector<CopyObject> copy;
    int counts[L_COUNT] = {};
    for (const PlacedObject& object : objects)
        copy.push_back({object.key, {object.list, counts[object.list]++}, &object.node});
    return copy;
}
}  // namespace

TEST(vprefab_text_reads_back_to_the_same_prefab_and_config_bytes) {
    Prefab prefab = two_meshes_and_a_light();
    bc::Node odd = field("clip_angle", 0x1f);  // a decal's u32 angle: type low nibble and extra byte kept
    odd.val = 4294967206u;
    odd.extra = 255;
    odd.count = 4;
    prefab.objects[2].node.kids.push_back(odd);
    prefab.objects[2].node.kids.push_back(table("primitive_geometries", {table("<a b>-<c>", {int_field("n", -1)})}));
    std::string text = prefab_text(prefab), error;
    Prefab read;
    CHECK(parse_prefab(text, read, error));
    CHECK_EQ(error, std::string());
    CHECK_EQ(prefab_text(read), text);
    CHECK_EQ(read.revision, 3);
    CHECK_EQ(read.description, prefab.description);
    CHECK(read.tags == prefab.tags);
    CHECK_EQ(read.objects.size(), 3u);
    CHECK(read.objects[0].collision.collision && read.objects[0].collision.walker);
    CHECK(!read.objects[1].collision.collision && !read.objects[1].collision.walker);
    CHECK_EQ(read.objects[2].list, (int)L_CLIENT);
    for (size_t at = 0; at < prefab.objects.size(); at++)
        CHECK(bc::dump(read.objects[at].node) == bc::dump(prefab.objects[at].node));
    const bc::Node* angle = read.objects[2].node.child("clip_angle");
    CHECK(angle && angle->type == 0x1f && angle->extra == 255 && angle->val == 4294967206u);
}

TEST(vprefab_refuses_a_newer_format_and_names_the_bad_line) {
    Prefab read;
    std::string error;
    CHECK(!parse_prefab("vprefab 2\nrevision 1\n", read, error));
    CHECK(error.find("format 2 is newer") != std::string::npos);
    CHECK(!parse_prefab("not a prefab\n", read, error));
    CHECK(!parse_prefab("vprefab 1\nobject 1 visual\n  position f3 1 2\nend\n", read, error));
    CHECK(error.rfind("line 3:", 0) == 0);
    CHECK(!parse_prefab("vprefab 1\nobject 1 visual\n  name string \"open\n", read, error));
    CHECK(!parse_prefab("vprefab 1\nobject 1 nowhere\nend\n", read, error));
    CHECK(!parse_prefab("vprefab 1\nobject 1 visual\nend\nobject 1 client\nend\n", read, error));
    CHECK(error.find("used twice") != std::string::npos);
    CHECK(!parse_prefab("vprefab 1\nobject 1 visual\n", read, error));
    CHECK(error.find("no \"end\"") != std::string::npos);
    CHECK(!parse_prefab("vprefab 1\ncolour \"red\"\n", read, error));
    CHECK(parse_prefab("# a comment\n\nvprefab 1\r\ntags\r\n", read, error));
    CHECK(read.objects.empty() && read.revision == 1);
}

TEST(ground_centre_is_the_middle_seen_from_above_at_the_lowest_point) {
    XMFLOAT3 centre = ground_centre({{{0, 2, 0}, {4, 5, 2}}, {{-2, -1, 6}, {0, 0, 8}}});
    CHECK_NEAR(centre.x, 1, 1e-6);
    CHECK_NEAR(centre.y, -1, 1e-6);
    CHECK_NEAR(centre.z, 4, 1e-6);
    XMFLOAT3 none = ground_centre({});
    CHECK(none.x == 0 && none.y == 0 && none.z == 0);
}

TEST(a_frame_moves_an_object_into_a_copy_and_back) {
    const float turn[3] = {0, 1.2f, 0};
    PrefabFrame frame = frame_at({10, 2, -5}, turn, 2);
    ObjectTransform local = read_transform(placed("props/box", {1, 0.5f, 2}, 0.3f, 1.5f));
    ObjectTransform world = frame_apply(frame, local);
    CHECK_NEAR(world.scale[0], 3, 1e-5);
    CHECK_NEAR(world.rotation[1], 1.5f, 1e-5);  // the turns add up: a pure yaw stays one
    CHECK_NEAR(world.rotation[0], 0, 1e-5);
    CHECK(near_transform(frame_remove(frame, world), local));
    PrefabFrame found = frame_between(local, world);
    CHECK_NEAR(found.scale, 2, 1e-5);
    CHECK_NEAR(found.position.x, 10, 1e-4);
    CHECK_NEAR(found.position.z, -5, 1e-4);
    ObjectTransform other = read_transform(placed("props/barrel", {-3, 0, 1}, -0.7f));
    CHECK(near_transform(frame_apply(found, other), frame_apply(frame, other)));
}

TEST(expand_places_each_object_and_its_meshes_collision_copies) {
    Project project = project_with_collision_templates();
    Prefab prefab = two_meshes_and_a_light();
    const float level[3] = {0, 0, 0};
    std::vector<PlacedObject> objects = expand_prefab(prefab, frame_at({100, 0, 0}, level, 1), project, both_kinds);
    CHECK_EQ(objects.size(), 5u);  // box, its two collision copies, barrel (no collision named), light
    CHECK_EQ(objects[1].key, std::string("1/collision"));
    CHECK_EQ(objects[2].key, std::string("1/walker_collision"));
    CHECK_EQ(objects[1].list, (int)L_COLLISION);
    CHECK_EQ(gets(&objects[1].node, "model_name"), std::string("resources/models/props/box.model/collision"));
    CHECK_EQ(getf(&objects[1].node, "cmask", 0), 16.f);  // the map's own entry copied
    float position[3];
    getv(&objects[2].node, "position", position);
    CHECK_NEAR(position[0], 101, 1e-5);
    CHECK_EQ(objects[4].list, (int)L_CLIENT);
    auto noCollision = [](const std::string&) {
        return CollisionKinds{};
    };
    CHECK_EQ(expand_prefab(prefab, frame_at({0, 0, 0}, level, 1), project, noCollision).size(), 3u);
}

TEST(an_update_adds_removes_and_changes_what_differs_from_the_prefab) {
    Project project = project_with_collision_templates();
    Prefab prefab = two_meshes_and_a_light();
    const float turn[3] = {0, 0.4f, 0};
    PrefabFrame frame = frame_at({5, 1, 5}, turn, 1);
    std::vector<PlacedObject> placedNow = expand_prefab(prefab, frame, project, both_kinds);
    std::vector<PlacedObject> copy = placedNow;
    CHECK(diff_copy(placedNow, as_copy(copy)).empty());
    PrefabFrame found = copy_frame(prefab, as_copy(copy));  // read from the anchor, the first object
    CHECK_NEAR(found.position.x, 5, 1e-4);
    CHECK_NEAR(found.position.z, 5, 1e-4);
    CHECK_NEAR(found.scale, 1, 1e-5);
    float nudged[3];
    getv(&copy[3].node, "position", nudged);
    nudged[0] += 0.0004f;  // rounding: no change
    setv(&copy[3].node, "position", nudged);
    CHECK(diff_copy(placedNow, as_copy(copy)).empty());
    copy[4].node.kids.push_back(text_field("light_kind", "spot"));      // the light changed
    copy.erase(copy.begin() + 3);                                       // the barrel deleted
    copy.push_back({"9", L_VISUAL, placed("props/extra", {0, 0, 0})});  // an object the prefab lacks
    CopyDiff diff = diff_copy(placedNow, as_copy(copy));
    CHECK_EQ(diff.added.size(), 1u);
    CHECK_EQ(placedNow[diff.added[0]].key, std::string("2"));
    CHECK_EQ(diff.removed.size(), 1u);
    CHECK_EQ(diff.changed.size(), 1u);
    CHECK_EQ(placedNow[diff.changed[0].second].key, std::string("3"));
}

TEST(merged_objects_keep_their_editor_data_guid_and_rounded_transform) {
    bc::Node existing = placed("props/box", {1, 0, 0});
    existing.kids.push_back(text_field("guid_path", "<a>-<b>-<1234>"));
    write_editor_text(existing, kGroupField, "house");
    bc::Node expected = placed("props/crate", {1.0002f, 0, 0});
    bc::Node merged = merged_object(existing, expected);
    CHECK_EQ(gets(&merged, "model_name"), std::string("props/crate"));
    CHECK_EQ(gets(&merged, "guid_path"), std::string("<a>-<b>-<1234>"));
    CHECK_EQ(read_editor_text(&merged, kGroupField), std::string("house"));
    float position[3];
    getv(&merged, "position", position);
    CHECK_EQ(position[0], 1.f);  // its own position kept: equal within the tolerance
}

TEST(links_are_editor_fields_that_unlink_and_copies_strip) {
    bc::Node object = placed("props/box", {0, 0, 0});
    std::vector<uint8_t> plain = bc::dump(object);
    write_link(object, {"Buildings/house", 7, "3/collision", 2});
    PrefabLink link = read_link(&object);
    CHECK(link.prefab == "Buildings/house" && link.instance == 7 && link.key == "3/collision" && link.revision == 2);
    for (const bc::Node& kid : object.kids)
        if (kid.name != "model_name" && kid.name != "position" && kid.name != "rotation" && kid.name != "scale")
            CHECK(is_editor_field(kid.name));
    bc::Node copy = object;
    strip_editor_fields(copy, true);
    CHECK(bc::dump(copy) == plain);
    remove_link(object);
    CHECK(bc::dump(object) == plain);
    CHECK(read_link(&object).prefab.empty());
}

TEST(linked_copies_are_found_by_their_links) {
    Project project = project_with_collision_templates();
    bc::Node first = placed("props/box", {0, 0, 0}), second = first, plain = first;
    write_link(first, {"Test/a", 1, "1", 1});
    write_link(second, {"Test/a", 4, "1", 1});
    project.root.get("render_visuals")->kids = {first, plain, second};
    std::map<int, std::vector<CopyObject>> copies = linked_copies(project, "Test/a");
    CHECK_EQ(copies.size(), 2u);
    CHECK(copies[4][0].at == (Sel{L_VISUAL, 2}));
    CHECK_EQ(next_instance(project), 5);
    CHECK(linked_copies(project, "Test/b").empty());
}

TEST(starter_prefab_from_a_prefabs_py_entry) {
    std::string json = R"({"name": "house@1,2", "source": "level_01/day_tdm", "anchor": "building/house",
        "objects": [{"model": "building/house", "p": [0, 0, 0], "r": [0, 1.5, 0], "s": [1, 1, 1], "collision": true},
                    {"model": "props/fence", "p": [3, 0.5, -1], "r": [0, 0, 0], "s": [2, 2, 2], "collision": false}]})";
    JVal item;
    const char* cursor = json.c_str();
    CHECK(json_parse(cursor, cursor + json.size(), item));
    Prefab prefab = starter_prefab(item);
    CHECK_EQ(prefab.objects.size(), 2u);
    CHECK(prefab.objects[0].collision.collision && prefab.objects[0].collision.walker);
    CHECK(!prefab.objects[1].collision.collision);
    CHECK_EQ(gets(&prefab.objects[1].node, "model_name"), std::string("props/fence"));
    ObjectTransform fence = read_transform(prefab.objects[1].node);
    CHECK(fence.position[0] == 3 && fence.scale[1] == 2);
    CHECK(std::find(prefab.tags.begin(), prefab.tags.end(), "starter") != prefab.tags.end());
}

TEST(the_library_saves_renames_and_deletes_prefab_files) {
    std::filesystem::path folder = test::scratch() / "prefab_library";
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);  // exists: no starter library
    PrefabLibrary library;
    CHECK(library_open(library, folder, folder / "none"));
    CHECK(library.entries.empty());
    std::string problem;
    CHECK(!library_save(library, "Bad/na:me", two_meshes_and_a_light(), problem));
    CHECK(library_save(library, "Village/house", two_meshes_and_a_light(), problem));
    CHECK(library_rename(library, "Village/house", "Town/big house", problem));
    library.writer.wait();
    CHECK(std::filesystem::exists(folder / "Town" / "big house.vprefab"));
    CHECK(!std::filesystem::exists(folder / "Village"));
    PrefabLibrary reopened;
    library_open(reopened, folder, folder / "none");
    CHECK_EQ(reopened.entries.size(), 1u);
    CHECK(find_prefab(reopened, "Town/big house") && find_prefab(reopened, "Town/big house")->prefab.revision == 3);
    CHECK(library_delete(reopened, "Town/big house", problem));
    CHECK(!std::filesystem::exists(folder / "Town"));
}
