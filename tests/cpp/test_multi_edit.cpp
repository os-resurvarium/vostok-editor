#include "core/common.h"
#include "project/multi_edit.h"
#include "test.h"
#include "test_nodes.h"

using test::array;
using test::int_field;
using test::table;
using test::text_field;
using test::vector_field;

TEST(mixed_values_and_components_are_found) {
    bc::Node first = vector_field("position", {1, 2, 3});
    bc::Node second = vector_field("position", {1, 5, 3});
    std::vector<bc::Node*> peers{&first, &second};
    CHECK(values_differ(peers));
    CHECK(!component_differs(peers, 0));
    CHECK(component_differs(peers, 1));
    CHECK(!component_differs(peers, 2));
    bc::Node same = vector_field("position", {1, 2, 3});
    CHECK(!values_differ({&first, &same}));
    bc::Node textA = text_field("name", "a");
    bc::Node textB = text_field("name", "b");
    CHECK(values_differ({&textA, &textB}));
    CHECK(!values_differ({&textA}));
    bc::Node number = int_field("name", 3);  // another kind under the same name differs too
    CHECK(values_differ({&textA, &number}));
}

TEST(a_component_change_keeps_the_other_components_of_each_peer) {
    bc::Node first = vector_field("position", {1, 2, 3});
    bc::Node second = vector_field("position", {7, 5, 9});
    set_component({&first, &second}, 1, 10);
    CHECK_EQ(first.floats()[0], 1.f);
    CHECK_EQ(first.floats()[1], 10.f);
    CHECK_EQ(second.floats()[0], 7.f);
    CHECK_EQ(second.floats()[1], 10.f);
    CHECK_EQ(second.floats()[2], 9.f);
}

TEST(a_value_is_copied_to_every_peer) {
    bc::Node first = text_field("name", "barrel");
    bc::Node second = text_field("name", "crate");
    bc::Node third = text_field("name", "a much longer name");
    first.set_text("fence");
    copy_value(first, {&first, &second, &third});
    CHECK_EQ(second.text(), std::string("fence"));
    CHECK_EQ(third.text(), std::string("fence"));
    CHECK(!values_differ({&first, &second, &third}));
}

TEST(children_are_matched_by_name_and_a_field_only_some_have_lists_only_those) {
    bc::Node light = table("", {text_field("name", "lamp"), int_field("range", 12)});
    bc::Node mesh = table("", {text_field("name", "box"), vector_field("position", {0, 0, 0})});
    std::vector<PeerField> fields = child_peers({&light, &mesh});
    CHECK_EQ(fields.size(), 3u);
    CHECK_EQ(fields[0].name, std::string("name"));
    CHECK_EQ(fields[0].peers.size(), 2u);
    CHECK_EQ(fields[1].name, std::string("range"));
    CHECK(fields[1].peers == std::vector<bc::Node*>{&light.kids[1]});
    CHECK_EQ(fields[2].name, std::string("position"));
    CHECK(fields[2].peers == std::vector<bc::Node*>{&mesh.kids[1]});
    // Array items are matched by position.
    bc::Node shortList = array("items", {int_field("", 1)});
    bc::Node longList = array("items", {int_field("", 1), int_field("", 2)});
    std::vector<PeerField> items = child_peers({&shortList, &longList});
    CHECK_EQ(items.size(), 2u);
    CHECK_EQ(items[1].name, std::string("1"));
    CHECK_EQ(items[1].peers.size(), 1u);
}
