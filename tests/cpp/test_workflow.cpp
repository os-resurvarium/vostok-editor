#include "app/command_registry.h"
#include "app/commands.h"
#include "core/common.h"
#include "core/fuzzy.h"
#include "core/settings.h"
#include "project/align.h"
#include "project/autosave.h"
#include "project/field_defaults.h"
#include "project/project.h"
#include "project/value_clipboard.h"
#include "test.h"
#include "test_nodes.h"
#include "tools/measure.h"

using test::array;
using test::int_field;
using test::table;
using test::text_field;
using test::vector_field;

TEST(fuzzy_matches_letters_in_order_in_any_case) {
    CHECK(fuzzy_score("sav", "Save") != kNoMatch);
    CHECK(fuzzy_score("SAVE", "save") != kNoMatch);
    CHECK_EQ(fuzzy_score("xyz", "Save"), kNoMatch);
    CHECK_EQ(fuzzy_score("evas", "Save"), kNoMatch);
    CHECK(fuzzy_score("sbt", "Save + bake into test copy") != kNoMatch);
    CHECK(fuzzy_score("save bake", "Save + bake into test copy") != kNoMatch);
    CHECK_EQ(fuzzy_score("save bake", "Save"), kNoMatch);
    CHECK_EQ(fuzzy_score("", "anything"), 0);
}

TEST(fuzzy_marks_the_letters_the_score_takes) {
    std::string text = "Save + bake into test copy";
    bool marks[64] = {};
    fuzzy_marks("sbt", text, marks);
    std::string taken;
    for (size_t at = 0; at < text.size(); at++)
        if (marks[at])
            taken += std::to_string(at) + " ";
    CHECK_EQ(taken, std::string("0 7 17 "));  // the word starts S, b, t
}

TEST(fuzzy_ranks_word_starts_runs_short_texts_and_the_name_part) {
    CHECK(fuzzy_score("ab", "alpha beta") > fuzzy_score("ab", "crab"));
    CHECK(fuzzy_score("bar", "barrel") > fuzzy_score("bar", "b_a_r"));
    CHECK(fuzzy_score("save", "Save") > fuzzy_score("save", "Save + bake into test copy"));
    CHECK(fuzzy_score("barrel", "props/barrel/barrel_02") > fuzzy_score("barrel", "props/barrel/puddle_03"));
    CHECK(fuzzy_score("tin", "props/garbage/prop_tin_can") > fuzzy_score("tin", "props/tinted/box"));
}

TEST(key_chords_read_and_write_as_text) {
    CHECK_EQ(chord_text(ImGuiMod_Ctrl | ImGuiKey_S), std::string("Ctrl+S"));
    CHECK_EQ(chord_text(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V), std::string("Ctrl+Shift+V"));
    CHECK_EQ(chord_text(ImGuiKey_F7), std::string("F7"));
    CHECK_EQ(chord_text(0), std::string(""));
    ImGuiKeyChord chord = -1;
    CHECK(parse_chord("ctrl+shift+v", chord));
    CHECK_EQ(chord, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V);
    CHECK(parse_chord("Space", chord));
    CHECK_EQ(chord, (int)ImGuiKey_Space);
    CHECK(parse_chord("none", chord));
    CHECK_EQ(chord, 0);
    CHECK(!parse_chord("Ctrl+Nothing", chord));
    CHECK(!parse_chord("Hyper+S", chord));
    for (ImGuiKeyChord sample : {ImGuiMod_Alt | ImGuiKey_1, (int)ImGuiKey_Delete, ImGuiMod_Ctrl | ImGuiKey_F8}) {
        CHECK(parse_chord(chord_text(sample), chord));
        CHECK_EQ(chord, sample);
    }
}

// A registry of four commands for the binding tests (no context is needed: nothing runs).
static CommandRegistry sample_registry() {
    CommandRegistry registry;
    for (auto [id, key] : {std::make_pair("file.save", ImGuiMod_Ctrl | ImGuiKey_S),
                           std::make_pair("tools.next_gizmo", (int)ImGuiKey_Space),
                           std::make_pair("edit.undo", ImGuiMod_Ctrl | ImGuiKey_Z), std::make_pair("view.log", 0)}) {
        CommandSpec spec;
        spec.id = id;
        spec.name = id;
        spec.group = std::string(id).substr(0, std::string(id).find('.'));
        spec.defaultKey = key;
        add_command(registry, spec);
    }
    return registry;
}

TEST(binding_conflicts_are_found_for_shared_and_reserved_keys) {
    CommandRegistry registry = sample_registry();
    CHECK(find_conflicts(registry).empty());
    registry.keys[1] = ImGuiMod_Ctrl | ImGuiKey_S;  // the gizmo onto Save's key
    std::vector<KeyConflict> conflicts = find_conflicts(registry);
    CHECK_EQ(conflicts.size(), 1u);
    CHECK_EQ(conflicts[0].commands.size(), 2u);
    CHECK(conflicts[0].reserved.empty());
    registry.keys[1] = ImGuiKey_Space;
    registry.keys[3] = ImGuiMod_Shift | ImGuiKey_W;  // a fly key (Shift flies faster)
    conflicts = find_conflicts(registry);
    CHECK_EQ(conflicts.size(), 1u);
    CHECK(!conflicts[0].reserved.empty());
    CHECK(reserved_use(ImGuiMod_Ctrl | ImGuiKey_W).empty());  // Ctrl+W: the camera does not fly
}

TEST(changed_bindings_go_through_the_settings_file_and_back) {
    CommandRegistry registry = sample_registry();
    registry.keys[1] = ImGuiMod_Alt | ImGuiKey_G;
    registry.keys[2] = 0;
    Settings written;
    written.settingsFile = test::scratch() / "bindings.ini";
    written.keyBindings = changed_bindings(registry);
    written.autosaveMinutes = 7;
    written.recentProjects = {"Survarium|level_03/day_tdm", "Survarium|level_01/day_tdm_v1"};
    save_settings(written);
    Settings read;
    read.settingsFile = written.settingsFile;
    CHECK(load_settings(read));
    CHECK_EQ(read.keyBindings.size(), 2u);
    CHECK_EQ(read.autosaveMinutes, 7);
    CHECK_EQ(read.recentProjects.size(), 2u);
    CHECK_EQ(read.recentProjects[0], std::string("Survarium|level_03/day_tdm"));
    CommandRegistry reloaded = sample_registry();
    apply_bindings(reloaded, read.keyBindings);
    CHECK_EQ(reloaded.keys[1], ImGuiMod_Alt | ImGuiKey_G);
    CHECK_EQ(reloaded.keys[2], 0);
    CHECK_EQ(reloaded.keys[0], ImGuiMod_Ctrl | ImGuiKey_S);     // not changed: its default
    apply_bindings(reloaded, {{"file.save", "Ctrl+Nothing"}});  // unreadable: the default stays
    CHECK_EQ(reloaded.keys[0], ImGuiMod_Ctrl | ImGuiKey_S);
}

TEST(settings_of_the_0_47_look_bake_are_dropped_and_the_rest_kept) {
    std::filesystem::path file = test::scratch() / "old.ini";
    FILE* out = _wfopen(file.c_str(), L"wb");
    CHECK(out != nullptr);
    if (!out)
        return;
    fputs("python=py -3\r\n"
          "[workspace]\r\n"
          "name=Survarium (Steam)\r\n"
          "game=C:\\Games\\Survarium\\game\r\n"
          "reference=C:\\Games\\Survarium 0.47\\game\r\n"
          "install=D:\\Vostok test copy\r\n"
          "data=\r\n"
          "bake_args=--env min_auto_exposure_value=11 --env max_auto_exposure_value=11 --add-map level_01/rain_tdm\r\n"
          "checksums=D:\\server\\map_checksums.json\r\n",
          out);
    fclose(out);
    Settings settings;
    settings.settingsFile = file;
    CHECK(load_settings(settings));
    CHECK_EQ(settings.python, std::string("py -3"));
    CHECK_EQ(settings.workspaces.size(), 1u);
    if (settings.workspaces.size() != 1)
        return;
    const Workspace& workspace = settings.workspaces[0];
    CHECK_EQ(workspace.game, std::string("C:\\Games\\Survarium\\game"));
    CHECK_EQ(workspace.reference, std::string("C:\\Games\\Survarium 0.47\\game"));
    CHECK_EQ(workspace.install, std::string("D:\\Vostok test copy"));
    save_settings(settings);
    std::vector<uint8_t> bytes = test::read_file(file);
    std::string saved(bytes.begin(), bytes.end());
    CHECK(saved.find("bake_args") == std::string::npos);
    CHECK(saved.find("checksums") == std::string::npos);
    CHECK(saved.find("reference=C:\\Games\\Survarium 0.47\\game\n") != std::string::npos);
    Settings reread;
    reread.settingsFile = file;
    CHECK(load_settings(reread));
    CHECK_EQ(reread.workspaces.size(), 1u);
}

TEST(recent_lists_keep_the_newest_first_once) {
    std::vector<std::string> recent;
    for (const char* entry : {"a", "b", "c", "b"})
        push_recent(recent, entry, 3);
    CHECK_EQ(recent.size(), 3u);
    CHECK_EQ(recent[0], std::string("b"));
    CHECK_EQ(recent[1], std::string("c"));
    push_recent(recent, "d", 3);
    CHECK_EQ(recent.back(), std::string("c"));
}

TEST(the_cheat_sheet_lists_bound_commands_by_group) {
    CommandRegistry registry = sample_registry();
    registry.commands[0].name = "Save <now> & go";
    std::string text = cheat_sheet_text(registry);
    CHECK(text.find("Ctrl+S") != std::string::npos);
    CHECK(text.find("view.log") == std::string::npos);  // no key: not on the sheet
    CHECK(text.find("\nfile\n") != std::string::npos);
    std::string html = cheat_sheet_html(registry);
    CHECK(html.find("Save &lt;now&gt; &amp; go") != std::string::npos);
    CHECK(html.find("<kbd>Space</kbd>") != std::string::npos);
}

TEST(autosave_names_sort_by_time_and_the_oldest_are_dropped) {
    std::string earlier = autosave_file_name(1795000000000);
    std::string later = autosave_file_name(1795000000001);
    CHECK(earlier < later);
    CHECK(autosave_file_name(1795000060000) > later);
    CHECK_EQ(earlier.substr(earlier.size() - 10), std::string(".vautosave"));
    CHECK_EQ(autosave_folder_name("level_03/day_tdm"), std::string("level_03+day_tdm"));
    std::vector<std::string> names{"20261127-120300-000.vautosave", "20261127-120000-000.vautosave", "notes.txt",
                                   "20261127-120600-000.vautosave", "20261127-120900-000.vautosave"};
    std::vector<std::string> dropped = autosaves_to_drop(names, 2);
    CHECK_EQ(dropped.size(), 2u);
    CHECK_EQ(dropped[0], std::string("20261127-120000-000.vautosave"));
    CHECK_EQ(dropped[1], std::string("20261127-120300-000.vautosave"));
    CHECK(autosaves_to_drop(names, 5).empty());
}

TEST(autosave_files_round_trip_and_cut_files_are_refused) {
    AutosaveFile written;
    written.map = "level_03/day_tdm";
    written.time = 1795000000;
    written.files = {{"projects/level_03/day_tdm/client_project", {1, 2, 3, '\n', 0}}, {"models/x.model/a", {}}};
    std::vector<uint8_t> bytes = encode_autosave(written);
    AutosaveFile read;
    CHECK(decode_autosave(bytes, read));
    CHECK_EQ(read.map, written.map);
    CHECK_EQ(read.time, written.time);
    CHECK_EQ(read.files.size(), 2u);
    CHECK(read.files[0] == written.files[0]);
    CHECK(read.files[1] == written.files[1]);
    AutosaveFile header;
    CHECK(decode_autosave(bytes, header, true));
    CHECK(header.files.empty() && header.map == written.map);
    bytes.resize(bytes.size() - 4);
    CHECK(!decode_autosave(bytes, read));
    CHECK(!decode_autosave(std::vector<uint8_t>{'x', '\n'}, read));
}

TEST(align_puts_each_side_at_the_selections) {
    std::vector<AxisRange> ranges{{0, 2}, {5, 6}, {-1, 3}};
    std::vector<float> low = align_offsets(ranges, ALIGN_MIN);
    CHECK_NEAR(low[0], -1, 1e-6);
    CHECK_NEAR(low[1], -6, 1e-6);
    CHECK_NEAR(low[2], 0, 1e-6);
    std::vector<float> high = align_offsets(ranges, ALIGN_MAX);
    CHECK_NEAR(high[0], 4, 1e-6);
    CHECK_NEAR(high[1], 0, 1e-6);
    std::vector<float> centre = align_offsets(ranges, ALIGN_CENTRE);  // the union -1..6 has its centre at 2.5
    CHECK_NEAR(centre[0], 1.5, 1e-6);
    CHECK_NEAR(centre[1], -3, 1e-6);
    CHECK_NEAR(centre[2], 1.5, 1e-6);
}

TEST(distribute_spaces_centres_evenly_and_keeps_the_outermost) {
    std::vector<AxisRange> ranges{{9, 11}, {0, 2}, {2, 3}, {4, 6}};  // centres 10, 1, 2.5, 5
    std::vector<float> offsets = distribute_offsets(ranges);
    CHECK_NEAR(offsets[0], 0, 1e-6);
    CHECK_NEAR(offsets[1], 0, 1e-6);
    CHECK_NEAR(offsets[2], 4 - 2.5, 1e-6);  // 1, 4, 7, 10
    CHECK_NEAR(offsets[3], 7 - 5, 1e-6);
    std::vector<float> two = distribute_offsets({{0, 1}, {5, 6}});
    CHECK(two[0] == 0 && two[1] == 0);
}

TEST(measure_gives_distance_height_and_path) {
    Measurement measured = measure_points({{0, 0, 0}, {3, 0, 4}, {3, 12, 4}});
    CHECK_NEAR(measured.distance, 13, 1e-5);
    CHECK_NEAR(measured.horizontal, 5, 1e-5);
    CHECK_NEAR(measured.height, 12, 1e-5);
    CHECK_NEAR(measured.path, 17, 1e-5);
    Measurement down = measure_points({{0, 10, 0}, {0, 4, 0}});
    CHECK_NEAR(down.height, -6, 1e-5);
    CHECK_NEAR(measure_points({{1, 2, 3}}).path, 0, 1e-6);
    CHECK(measurement_text(measured, 3).find("path 17.00 m") != std::string::npos);
}

TEST(the_history_keeps_the_saved_state_through_trims_drops_and_new_commands) {
    Project project;
    project.loaded = true;
    project.root = table("", {int_field("value", 0)});
    for (int edit = 1; edit <= 3; edit++) {
        begin_command(project, "edit " + std::to_string(edit));
        project.root.kids[0].val = (uint32_t)edit;
    }
    CHECK_EQ(project.history.savedAt, 0);
    project.history.savedAt = project.history.done;  // as Save marks it
    project.history.done = 1;                        // two commands undone (their state is kept in the history)
    begin_command(project, "edit after undo");
    CHECK_EQ(project.history.savedAt, -1);  // the saved state was dropped with the undone commands
    project.root.kids[0].val = 9;
    project.history.savedAt = project.history.done;
    for (int edit = 0; edit < 45; edit++) {
        begin_command(project, "more");
        project.root.kids[0].val = (uint32_t)(100 + edit);
    }
    CHECK_EQ(project.history.savedAt, -1);  // trimmed away: more than 40 commands since
}

TEST(copied_values_paste_onto_fields_of_the_same_name_and_kind) {
    bc::Node source =
        table("", {text_field("guid_path", "<a>"), vector_field("position", {1, 2, 3}), int_field("range", 12),
                   text_field("name", "lamp"), table("light", {int_field("power", 3)})});
    std::vector<CopiedValue> values = copy_values(source);
    CHECK_EQ(values.size(), 3u);  // range, name, light: no guid, no transform
    bc::Node target =
        table("", {text_field("guid_path", "<b>"), vector_field("position", {7, 7, 7}), text_field("range", "far"),
                   text_field("name", "other"), table("light", {int_field("power", 1), int_field("extra", 5)})});
    CHECK_EQ(paste_values(values, {&target}), 2);  // range differs in kind: left alone
    CHECK_EQ(target.child("name")->text(), std::string("lamp"));
    CHECK_EQ(target.child("light")->kids.size(), 1u);
    CHECK_EQ(target.child("light")->kids[0].as_int(), 3);
    CHECK_EQ(target.child("range")->text(), std::string("far"));
    CHECK_EQ(target.child("guid_path")->text(), std::string("<b>"));
    CHECK_EQ(target.child("position")->floats()[0], 7.f);
}

TEST(shipped_values_are_found_by_guid_name_or_place_and_model) {
    auto map = [](float lampRange, const char* meshModel) {
        Project project;
        project.loaded = true;
        bc::Node lamp = table("", {text_field("guid_path", "<lamp>"), int_field("range", (int)lampRange)});
        bc::Node spawn = table("", {text_field("full_name", "spawn_1"), int_field("team", 1)});
        bc::Node mesh = table("", {text_field("model_name", meshModel), vector_field("scale", {1, 1, 1})});
        project.root = table("", {array("render_visuals", {mesh}), array("client_objects", {spawn, lamp})});
        return project;
    };
    ShippedMap shipped;
    shipped.map = map(10, "props/box");
    shipped.found = true;
    index_shipped(shipped);
    Project edited = map(25, "props/box");
    obj(edited, L_CLIENT, 0)->child("team")->val = 2;
    CHECK_EQ(shipped_field(shipped, edited, {L_CLIENT, 1}, {"range"})->as_int(), 10);
    CHECK_EQ(reset_to_shipped(edited, shipped, {{L_CLIENT, 1}, {L_CLIENT, 0}}, {"range"}), 1);  // spawn has no range
    CHECK_EQ(obj(edited, L_CLIENT, 1)->child("range")->as_int(), 10);
    CHECK_EQ(shipped_field(shipped, edited, {L_CLIENT, 0}, {"team"})->as_int(), 1);
    CHECK(shipped_field(shipped, edited, {L_VISUAL, 0}, {"scale"}) != nullptr);
    Project replaced = map(10, "props/crate");  // another model at that place: not the shipped mesh
    CHECK(shipped_field(shipped, replaced, {L_VISUAL, 0}, {"scale"}) == nullptr);
}
