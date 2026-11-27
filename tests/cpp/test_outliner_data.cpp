#include "app/editor.h"
#include "core/nodes.h"
#include "project/bookmarks.h"
#include "project/editor_data.h"
#include "project/editor_groups.h"
#include "project/editor_layers.h"
#include "project/project.h"
#include "project/visibility.h"
#include "test.h"
#include "test_nodes.h"
#include "tools/viewport.h"

using test::array;
using test::table;
using test::text_field;
using test::vector_field;

namespace {
bc::Node mesh_at(float east) {
    return table("", {text_field("model_name", "props/box"), vector_field("position", {east, 0, 0})});
}
std::unique_ptr<Editor> editor_with_meshes(int count) {
    auto editor = std::make_unique<Editor>();
    std::vector<bc::Node> meshes;
    for (int index = 0; index < count; index++)
        meshes.push_back(mesh_at((float)index));
    editor->project.root = table("", {array("render_visuals", meshes)});
    editor->project.loaded = true;
    for (int index = 0; index < count; index++) {
        Inst inst;
        inst.list = L_VISUAL;
        inst.index = index;
        editor->project.inst.push_back(inst);
    }
    refresh_editor_fields(editor->project);
    return editor;
}
std::vector<int> selected(const Editor& editor) {
    std::vector<int> indices;
    for (const Sel& object : editor.selSet)
        indices.push_back(object.index);
    return indices;
}
std::vector<Sel> meshes(std::initializer_list<int> indices) {
    std::vector<Sel> objects;
    for (int index : indices)
        objects.push_back({L_VISUAL, index});
    return objects;
}
}  // namespace

TEST(editor_fields_survive_save_and_load_and_clear_to_the_original_bytes) {
    bc::Node root = table("", {array("render_visuals", {mesh_at(1)})});
    std::vector<uint8_t> original = bc::dump(root);
    bc::Node& object = root.kids[0].kids[0];
    write_editor_flag(object, kHiddenField, true);
    write_editor_flag(object, kFrozenField, true);
    write_editor_text(object, kGroupField, "fence");
    write_editor_text(object, kLayerField, "props");
    write_editor_text(object, kSetsField, with_name(with_name("", "west", true), "doors", true));
    Camera camera;
    camera.pos = {1.5f, 20.25f, -3};
    camera.yaw = 0.75f;
    camera.pitch = -0.5f;
    write_bookmark(root, 4, camera);
    bc::Node loaded = bc::load(bc::dump(root));
    const bc::Node* readBack = &loaded.child("render_visuals")->kids[0];
    CHECK(read_editor_flag(readBack, kHiddenField));
    CHECK(read_editor_flag(readBack, kFrozenField));
    CHECK_EQ(read_editor_text(readBack, kGroupField), std::string("fence"));
    CHECK_EQ(read_editor_text(readBack, kLayerField), std::string("props"));
    CHECK(split_names(read_editor_text(readBack, kSetsField)) == (std::vector<std::string>{"doors", "west"}));
    Camera recalled;
    CHECK(read_bookmark(loaded, 4, recalled));
    CHECK_EQ(recalled.pos.y, 20.25f);
    CHECK_EQ(recalled.yaw, 0.75f);
    CHECK_EQ(recalled.pitch, -0.5f);
    CHECK(!read_bookmark(loaded, 5, recalled));
    // Cleared again (flags off, names empty), the object has its original bytes.
    write_editor_flag(object, kHiddenField, false);
    write_editor_flag(object, kFrozenField, false);
    for (const char* field : {kGroupField, kLayerField, kSetsField})
        write_editor_text(object, field, "");
    root.kids.erase(root.kids.begin() + 1);  // the bookmarks
    CHECK(bc::dump(root) == original);
}

TEST(copies_leave_editor_fields_behind_duplicates_keep_their_layer) {
    bc::Node object = mesh_at(0);
    write_editor_flag(object, kHiddenField, true);
    write_editor_text(object, kGroupField, "fence");
    write_editor_text(object, kLayerField, "props");
    write_editor_text(object, kSetsField, "west");
    bc::Node duplicate = object;
    strip_editor_fields(duplicate, true);
    CHECK_EQ(read_editor_text(&duplicate, kLayerField), std::string("props"));
    CHECK(read_editor_text(&duplicate, kGroupField).empty());
    CHECK(read_editor_text(&duplicate, kSetsField).empty());
    CHECK(!read_editor_flag(&duplicate, kHiddenField));
    bc::Node fromTemplate = object;
    strip_editor_fields(fromTemplate);
    CHECK(bc::dump(table("", {fromTemplate})) == bc::dump(table("", {mesh_at(0)})));
}

TEST(a_group_selects_together_except_inside_it) {
    std::unique_ptr<Editor> editor = editor_with_meshes(5);
    CHECK_EQ(make_group(*editor, meshes({0, 1}), "fence"), std::string("fence"));
    CHECK_EQ(make_group(*editor, meshes({2, 3}), ""), std::string("group"));
    CHECK_EQ(free_group_name(editor->project, "group"), std::string("group 2"));
    CHECK(group_names(editor->project) == (std::vector<std::string>{"fence", "group"}));
    // One member picked: the whole group, the picked one primary.
    select_clicked(*editor, {L_VISUAL, 1}, false);
    CHECK(selected(*editor) == (std::vector<int>{0, 1}));
    CHECK_EQ(editor->sel.index, 1);
    // Ctrl adds another group, Ctrl on a selected member removes its whole group.
    select_clicked(*editor, {L_VISUAL, 3}, true);
    CHECK(selected(*editor) == (std::vector<int>{0, 1, 2, 3}));
    select_clicked(*editor, {L_VISUAL, 0}, true);
    CHECK(selected(*editor) == (std::vector<int>{2, 3}));
    // An object without a group selects alone.
    select_clicked(*editor, {L_VISUAL, 4}, false);
    CHECK(selected(*editor) == (std::vector<int>{4}));
    // Inside a group its members select alone; leaving it, the selection grows to the group again.
    enter_group(*editor, "fence");
    select_clicked(*editor, {L_VISUAL, 1}, false);
    CHECK(selected(*editor) == (std::vector<int>{1}));
    CHECK(with_groups(editor->project, "fence", meshes({0, 2})).size() == 3);  // the other group still whole
    leave_group(*editor);
    CHECK(selected(*editor) == (std::vector<int>{0, 1}));
    CHECK_EQ(editor->sel.index, 1);
}

TEST(group_commands_are_named_and_rename_and_ungroup_every_member) {
    std::unique_ptr<Editor> editor = editor_with_meshes(4);
    make_group(*editor, meshes({0, 1, 2}), "fence");
    rename_group(*editor, "fence", "wall");
    CHECK(group_members(editor->project, "wall").size() == 3);
    CHECK(group_members(editor->project, "fence").empty());
    ungroup(*editor, meshes({1}));  // one member: the whole group dissolves
    CHECK(group_names(editor->project).empty());
    const History& history = editor->project.history;
    CHECK_EQ(history.done, 3);
    CHECK_EQ(history.commands[0].name, std::string("Group"));
    CHECK_EQ(history.commands[1].name, std::string("Rename group"));
    CHECK_EQ(history.commands[2].name, std::string("Ungroup"));
}

TEST(hidden_and_frozen_objects_leave_the_selection_and_isolation_hides_the_rest) {
    std::unique_ptr<Editor> editor = editor_with_meshes(4);
    select_set(*editor, meshes({0, 1, 2}));
    set_frozen(*editor, meshes({1}), true);
    CHECK(selected(*editor) == (std::vector<int>{0, 2}));
    const std::vector<Inst>& inst = editor->project.inst;
    CHECK(inst_shown(*editor, inst[1]));  // frozen: still drawn
    CHECK(!inst_selectable(*editor, inst[1]));
    CHECK(inst_selectable(*editor, inst[0]));
    // Isolation: only the selection shown, objects added later too; ended, all shown again.
    editor->view.isolating = true;
    editor->view.kept = {sel_key(L_VISUAL, 0)};
    editor->view.listSizes[L_VISUAL] = 3;
    CHECK(inst_shown(*editor, inst[0]));
    CHECK(!inst_shown(*editor, inst[2]));
    CHECK(inst_shown(*editor, inst[3]));  // added after the isolation began
    {
        AllObjectsShown allShown(*editor);  // a data tool sees everything, frozen or isolated
        CHECK(inst_shown(*editor, inst[2]));
        CHECK(inst_selectable(*editor, inst[1]));
    }
    CHECK(!inst_shown(*editor, inst[2]));
    editor->project.root.kids[0].kids.resize(2);  // shorter than when the isolation began: it ends
    check_isolation(*editor);
    CHECK(!editor->view.isolating);
}

TEST(layers_and_selection_sets) {
    std::unique_ptr<Editor> editor = editor_with_meshes(4);
    move_to_layer(*editor, meshes({0, 1}), "props");
    move_to_layer(*editor, meshes({2}), "trees");
    CHECK(layer_names(editor->project) == (std::vector<std::string>{"props", "trees"}));
    rename_layer(*editor, "trees", "props");  // into an existing name: merged
    CHECK(layer_members(editor->project, "props").size() == 3);
    move_to_layer(*editor, meshes({0}), "");
    CHECK(layer_members(editor->project, "props").size() == 2);
    add_to_set(*editor, meshes({0, 2}), "doors");
    add_to_set(*editor, meshes({2, 3}), "west");
    CHECK(set_names(editor->project) == (std::vector<std::string>{"doors", "west"}));
    CHECK(set_members(editor->project, "west").size() == 2);
    remove_from_set(*editor, meshes({2}), "doors");
    CHECK(set_members(editor->project, "doors").size() == 1);
    delete_set(*editor, "west");
    CHECK(set_names(editor->project) == (std::vector<std::string>{"doors"}));
    CHECK_EQ(editor->project.history.commands.back().name, std::string("Delete set"));
}
