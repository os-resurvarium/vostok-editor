#include "core/common.h"
#include "project/project.h"
#include "test.h"
#include "ui/outliner.h"

namespace {
Inst object(int list, int index, const std::string& label, const std::string& type, const std::string& layer = "",
            const std::string& group = "") {
    Inst inst;
    inst.list = list;
    inst.index = index;
    inst.label = label;
    inst.type = type;
    inst.layer = layer;
    inst.group = group;
    return inst;
}
// A project of five meshes (two in layer "props", one of them and a loose one in group "fence") and two client
// objects (a light and a sound).
Project sample_project() {
    Project project;
    project.inst = {object(L_VISUAL, 0, "props/barrel", "mesh", "props", "fence"),
                    object(L_VISUAL, 1, "props/crate", "mesh", "props"),
                    object(L_VISUAL, 2, "walls/wall_01", "mesh"),
                    object(L_VISUAL, 3, "walls/gate", "mesh", "", "fence"),
                    object(L_VISUAL, 4, "walls/wall_02", "mesh"),
                    object(L_CLIENT, 0, "lamp", "omni_light"),
                    object(L_CLIENT, 1, "wind", "object_sound")};
    return project;
}
// The rows as "depth type name count" lines, objects by label.
std::vector<std::string> describe(const Project& project, const OutlinerTree& tree) {
    std::vector<std::string> lines;
    for (const OutlinerRow& row : tree.rows) {
        std::string name = row.inst >= 0      ? project.inst[row.inst].label
                           : row.name.empty() ? kListName[row.list]
                                              : row.name;
        lines.push_back(std::to_string(row.depth) + " " + name + " " + std::to_string(row.count));
    }
    return lines;
}
std::set<std::string> all_open() {
    return {outliner_key(L_VISUAL), outliner_key(L_CLIENT), outliner_key(L_VISUAL, "props"),
            outliner_key(L_VISUAL, "props", "fence"), outliner_key(L_VISUAL, "", "fence")};
}
}  // namespace

TEST(object_kinds_come_from_the_list_and_the_client_type) {
    Project project = sample_project();
    CHECK_EQ((int)object_kind(project.inst[0]), (int)OK_VISUAL);
    CHECK_EQ((int)object_kind(project.inst[5]), (int)OK_LIGHT);
    CHECK_EQ((int)object_kind(project.inst[6]), (int)OK_SOUND);
    CHECK_EQ((int)object_kind(object(L_CLIENT, 2, "core", "timeout_anomaly_core")), (int)OK_ANOMALY);
    CHECK_EQ((int)object_kind(object(L_CLIENT, 3, "probe", "environment_probe")), (int)OK_CLIENT);
    CHECK_EQ((int)object_kind(object(L_RESPAWN, 0, "", "respawn")), (int)OK_SPAWN);
    CHECK_EQ((int)object_kind(object(L_ZONE, 0, "", "zone")), (int)OK_ZONE);
}

TEST(the_filter_uses_chips_and_the_search_syntax) {
    Project project = sample_project();
    OutlinerFilter filter;
    filter.kinds = 1u << OK_LIGHT;
    CHECK(outliner_matches(filter, project.inst[5]));
    CHECK(!outliner_matches(filter, project.inst[0]));
    filter.kinds = 0;
    filter.query = parse_search("wall !02");
    CHECK(outliner_matches(filter, project.inst[2]));
    CHECK(!outliner_matches(filter, project.inst[4]));
    filter.query = parse_search("t:sound");
    CHECK(outliner_matches(filter, project.inst[6]));
    CHECK(!outliner_matches(filter, project.inst[5]));
    filter.query = parse_search("in:walls/ wall_0?");
    CHECK(outliner_matches(filter, project.inst[2]));
    CHECK(!outliner_matches(filter, project.inst[3]));
    filter.query = parse_search("OMNI");  // the type matches too, in any case
    CHECK(outliner_matches(filter, project.inst[5]));
}

TEST(the_tree_goes_list_layer_group_object_with_counts) {
    Project project = sample_project();
    OutlinerTree tree = build_outliner_tree(project, {}, all_open());
    std::vector<std::string> expected = {"0 Meshes 5",         "1 props 2",         "2 fence 1",
                                         "3 props/barrel 1",   "2 props/crate 1",   "1 fence 1",
                                         "2 walls/gate 1",     "1 walls/wall_01 1", "1 walls/wall_02 1",
                                         "0 Lights, sounds and effects 2", "1 lamp 1",          "1 wind 1"};
    CHECK(describe(project, tree) == expected);
    CHECK_EQ(tree.order.size(), 7u);
}

TEST(closed_headers_hide_their_rows_but_keep_their_objects) {
    Project project = sample_project();
    std::set<std::string> open = all_open();
    open.erase(outliner_key(L_VISUAL, "props"));
    open.erase(outliner_key(L_CLIENT));
    OutlinerTree tree = build_outliner_tree(project, {}, open);
    std::vector<std::string> expected = {"0 Meshes 5",        "1 props 2",         "1 fence 1",
                                         "2 walls/gate 1",    "1 walls/wall_01 1", "1 walls/wall_02 1",
                                         "0 Lights, sounds and effects 2"};
    CHECK(describe(project, tree) == expected);
    const OutlinerRow& props = tree.rows[1];
    CHECK_EQ(project.inst[tree.order[props.first]].label, std::string("props/barrel"));  // the closed layer's objects
    CHECK_EQ(tree.order.size(), 7u);
    OutlinerFilter lights;
    lights.kinds = 1u << OK_LIGHT;
    CHECK(describe(project, build_outliner_tree(project, lights, {})) ==
          std::vector<std::string>{"0 Lights, sounds and effects 1"});
}
