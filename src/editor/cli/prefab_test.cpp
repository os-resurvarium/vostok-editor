// Headless --prefab-test and --prefab-bench: prefabs on a real map, offscreen.
#include "cli/cli.h"
#include "app/commands.h"
#include "app/editor.h"
#include "browser/prefab_library.h"
#include "core/nodes.h"
#include "core/settings.h"
#include "project/editor_data.h"
#include "project/editor_groups.h"
#include "project/edits.h"
#include "project/prefabs.h"
#include "project/project.h"
#include "render/renderer.h"
#include "tools/edit_tools.h"
#include "tools/picking.h"
#include "ui/ui.h"

static const std::string kCatalog = "Test";
static const std::string kName = "test house";
static const std::string kAdded = "props/cover/plywood_01";
static const int kCopies = 10;

struct PrefabTest {
    Editor& editor;
    Renderer& renderer;
    UiState& ui;
    std::string id = prefab_id(kCatalog, kName);
    std::string report;
    bool ok = true;
};

static void check(PrefabTest& test, bool passed, const std::string& what) {
    test.report += (passed ? "  ok   " : "  FAIL ") + what + "\n";
    test.ok &= passed;
}
static std::string last_command(const Editor& editor) {
    const History& history = editor.project.history;
    return history.done > 0 ? history.commands[history.done - 1].name : "";
}
static XMFLOAT3 position_of(const Project& project, const Sel& object) {
    float position[3] = {0, 0, 0};
    getv(obj(project, object.list, object.index), "position", position);
    return {position[0], position[1], position[2]};
}
static float flat_distance(XMFLOAT3 first, XMFLOAT3 second) {
    return hypotf(first.x - second.x, first.z - second.z);
}
static bool copies_match(Editor& editor, const Prefab& prefab, const std::string& id) {
    for (const auto& [instance, objects] : linked_copies(editor.project, id)) {
        auto kinds = [&](const std::string& model) {
            return model_collision_kinds(editor.vfs, model);
        };
        std::vector<PlacedObject> expected = expand_prefab(prefab, copy_frame(prefab, objects), editor.project, kinds);
        if (!diff_copy(expected, objects).empty())
            return false;
    }
    return true;
}
static std::vector<uint8_t> group_bytes(Editor& editor, const std::string& group) {
    std::vector<uint8_t> bytes;
    for (int list = 0; list < L_COUNT; list++)
        if (const bc::Node* objects = list_node(editor.project, list))
            for (const bc::Node& object : objects->kids)
                if (read_editor_text(&object, kGroupField) == group) {
                    std::vector<uint8_t> objectBytes = bc::dump(object);
                    bytes.insert(bytes.end(), objectBytes.begin(), objectBytes.end());
                }
    return bytes;
}

// The starter library is made from the three starter catalogs the first time the library opens.
static void test_starter(PrefabTest& test) {
    PrefabLibrary* library = open_library(test.editor);
    std::set<std::string> catalogs;
    for (const PrefabEntry& entry : library->entries)
        catalogs.insert(prefab_catalog(entry.id));
    const PrefabEntry* factory = find_prefab(*library, "Buildings/factory@42,160");
    check(test,
          library->entries.size() == 47 && catalogs == std::set<std::string>{"Buildings", "Landmarks", "Rudnya"} &&
              factory && factory->prefab.objects.size() == 338,
          "starter library: " + std::to_string(library->entries.size()) + " prefabs in " +
              std::to_string(catalogs.size()) + " catalogs (" + library->report + ")");
}
static std::vector<Sel> pick_selection(Editor& editor) {
    std::vector<Sel> selection;
    const bc::Node* visuals = list_node(editor.project, L_VISUAL);
    for (int index = 0; visuals && index < (int)visuals->kids.size() && selection.empty(); index++)
        if (!paired_collision(editor.project, index).empty())
            selection.push_back({L_VISUAL, index});
    if (selection.empty())
        return selection;
    XMFLOAT3 first = position_of(editor.project, selection[0]);
    Sel mesh, light;
    float meshDistance = 1e30f, lightDistance = 1e30f;
    for (const Inst& inst : editor.project.inst) {
        float distance = flat_distance(first, inst.pos);
        bool otherMesh = inst.list == L_VISUAL && inst.index != selection[0].index &&
                         !paired_collision(editor.project, inst.index).empty();
        if (otherMesh && distance < meshDistance) {
            mesh = {inst.list, inst.index};
            meshDistance = distance;
        }
        if (inst.list == L_CLIENT && inst.type == "light" && distance < lightDistance) {
            light = {inst.list, inst.index};
            lightDistance = distance;
        }
    }
    if (mesh.valid())
        selection.push_back(mesh);
    if (light.valid())
        selection.push_back(light);
    return selection;
}
static void test_save(PrefabTest& test, const std::vector<Sel>& selection) {
    Editor& editor = test.editor;
    int done = editor.project.history.done;
    PrefabMeta meta{kName, kCatalog, "Vostok Editor tests", "Two meshes and a light", {"test", "house"}};
    bool saved = save_prefab(editor, test.renderer, selection, meta);
    editor.prefabs.writer.wait();
    const PrefabEntry* entry = find_prefab(editor.prefabs, test.id);
    std::vector<uint8_t> bytes;
    Prefab read;
    std::string error;
    bool fileOk = entry && file_bytes(entry->file, bytes) &&
                  parse_prefab(std::string(bytes.begin(), bytes.end()), read, error) &&
                  prefab_text(read) == std::string(bytes.begin(), bytes.end());
    check(test, saved && editor.project.history.done == done && fileOk,
          "saved as " + test.id + ": no command, the .vprefab file reads back to the same text " + error);
    if (!entry)
        return;
    const Prefab& prefab = entry->prefab;
    std::vector<std::pair<XMFLOAT3, XMFLOAT3>> boxes;
    for (const Sel& object : selection)
        boxes.push_back({inst_of(editor.project, object.list, object.index)->wmin,
                         inst_of(editor.project, object.list, object.index)->wmax});
    XMFLOAT3 pivot = ground_centre(boxes), world = position_of(editor.project, selection[0]);
    ObjectTransform local = read_transform(prefab.objects[0].node);
    bool aboutPivot = fabsf(local.position[0] + pivot.x - world.x) < 1e-3f &&
                      fabsf(local.position[1] + pivot.y - world.y) < 1e-3f &&
                      fabsf(local.position[2] + pivot.z - world.z) < 1e-3f;
    bool kinds = prefab.objects[0].collision.collision || prefab.objects[0].collision.walker;
    check(test, prefab.objects.size() == 3 && prefab.objects[2].list == L_CLIENT && kinds && aboutPivot,
          "3 objects (2 meshes with their collision kinds, the light), saved about the ground centre");
}
static std::string test_place(PrefabTest& test, XMFLOAT3 centre) {
    Editor& editor = test.editor;
    int done = editor.project.history.done;
    int placed = 0;
    for (int copy = 0; copy < kCopies; copy++) {
        float angle = copy * XM_2PI / kCopies;
        XMFLOAT3 at{centre.x + 60 * cosf(angle), centre.y + 200, centre.z + 60 * sinf(angle)};
        Hit ground = ground_below(editor, at.x, at.z, at.y);
        at.y = ground.inst >= 0 ? ground.point.y : centre.y;
        const float turn[3] = {0, angle, 0};
        placed += place_prefab(editor, test.renderer, test.id, frame_at(at, turn, 1), true, "Place prefab") > 0;
    }
    std::map<int, std::vector<CopyObject>> copies = linked_copies(editor.project, test.id);
    check(test,
          placed == kCopies && editor.project.history.done == done + kCopies &&
              last_command(editor) == "Place prefab " + kName && copies.size() == (size_t)kCopies,
          std::to_string(kCopies) + " linked copies, each one command \"" + last_command(editor) + "\"");
    std::vector<CopyObject> first = copies.begin()->second;
    select_clicked(editor, first[0].at, false);
    check(test, editor.selSet.size() == first.size() && first.size() > 3,
          "a click on one object of a linked copy selects its group: all " + std::to_string(first.size()) +
              " objects (with the collision copies)");
    editor.tools.placeLinked = false;
    editor.tools.placeRandomYaw = false;
    editor.tools.placeYaw = 0;
    editor.tools.snapGrid = true;
    editor.tools.gridStep = 1;
    XMVECTOR rayOrigin = XMVectorSet(centre.x + 7.3f, centre.y + 300, centre.z - 95.6f, 1);
    int dropped = drop_prefab(editor, test.renderer, test.id, rayOrigin, XMVectorSet(0, -1, 0, 0), false);
    std::string group = read_editor_text(obj(editor.project, editor.sel.list, editor.sel.index), kGroupField);
    XMFLOAT3 pivotAt{editor.tools.ghostPosition[0], editor.tools.ghostPosition[1], editor.tools.ghostPosition[2]};
    bool plain = !selection_linked(editor) && group_members(editor.project, group).size() == (size_t)dropped;
    check(test,
          dropped > 0 && last_command(editor) == "Drag in " + kName && plain && pivotAt.x == roundf(centre.x + 7.3f) &&
              pivotAt.z == roundf(centre.z - 95.6f),
          "a copy dragged in: one command \"" + last_command(editor) + "\", " + std::to_string(dropped) +
              " plain objects in one group, its pivot under the cursor on the 1 m grid");
    return group;
}
static void test_apply(PrefabTest& test, const std::string& plainGroup) {
    Editor& editor = test.editor;
    if (linked_copies(editor.project, test.id).empty())
        return;
    std::vector<CopyObject> first = linked_copies(editor.project, test.id).begin()->second;
    std::string group = read_editor_text(first[0].node, kGroupField);
    Sel moved, light;
    for (const CopyObject& object : first) {
        moved = object.key == "2" ? object.at : moved;
        light = object.at.list == L_CLIENT ? object.at : light;
    }
    select_only(editor, moved);
    transform_sel(editor, test.renderer, {1.5f, 0, 0}, 0, 1);
    begin_command(editor.project, "Delete");
    delete_objects(editor, test.renderer, {light});
    XMFLOAT3 at = position_of(editor.project, linked_copies(editor.project, test.id).begin()->second[0].at);
    const float spot[3] = {at.x + 3, at.y, at.z + 3};
    int added = place_model(editor, test.renderer, kAdded, spot, true);
    make_group(editor, {{L_VISUAL, added}}, group);
    std::vector<uint8_t> plainBefore = group_bytes(editor, plainGroup);
    std::vector<uint8_t> before = project_bytes(editor);
    int done = editor.project.history.done;
    Sel linkedMember = linked_copies(editor.project, test.id).begin()->second[0].at;
    bool applied = apply_to_prefab(editor, test.renderer, {{L_VISUAL, added}, linkedMember});
    std::vector<uint8_t> after = project_bytes(editor);
    const Prefab& prefab = find_prefab(editor.prefabs, test.id)->prefab;
    bool match = copies_match(editor, prefab, test.id);
    check(test,
          applied && editor.project.history.done == done + 1 &&
              last_command(editor) == "Apply changes to prefab " + kName && prefab.revision == 2 &&
              prefab.objects.size() == 3 && prefab.objects[2].list == L_VISUAL,
          "apply: one command \"" + last_command(editor) + "\", revision 2: the moved mesh, no light, the added mesh");
    check(test, match && linked_copies(editor.project, test.id).size() == (size_t)kCopies,
          "all " + std::to_string(kCopies) + " linked copies match the prefab");
    check(test, group_bytes(editor, plainGroup) == plainBefore, "the plain copy is unchanged");
    undo(editor, test.renderer);
    bool undone = project_bytes(editor) == before;
    redo(editor, test.renderer);
    check(test, undone && project_bytes(editor) == after, "undo gives the bytes before, redo the bytes after");
}
static void test_unlink(PrefabTest& test) {
    Editor& editor = test.editor;
    if (linked_copies(editor.project, test.id).empty())
        return;
    CopyObject object = linked_copies(editor.project, test.id).begin()->second[0];
    std::string group = read_editor_text(object.node, kGroupField);
    int unlinked = unlink_prefab(editor, {object.at});
    bool kept = group_members(editor.project, group).size() > 0;
    check(test,
          unlinked == 1 && last_command(editor) == "Unlink prefab" &&
              linked_copies(editor.project, test.id).size() == (size_t)kCopies - 1 && kept,
          "unlink: one command, " + std::to_string(kCopies - 1) +
              " linked copies left, the unlinked one still grouped");
}
static void test_reload(PrefabTest& test, const std::string& map) {
    Editor& editor = test.editor;
    bool saved = save_project(editor);
    bool reopened = open_project(editor, test.renderer, map);
    size_t objects = editor.project.inst.size();
    check(test,
          saved && reopened && linked_copies(editor.project, test.id).size() == (size_t)kCopies - 1 &&
              editor.log.status.rfind("opened", 0) == 0,
          "saved and reopened: " + std::to_string(kCopies - 1) + " linked copies kept, nothing reported");
    const PrefabEntry* entry = find_prefab(editor.prefabs, test.id);
    if (!entry)
        return;
    fs::path file = entry->file, aside = file;
    aside += ".aside";
    std::vector<uint8_t> bytes;
    file_bytes(file, bytes);
    std::string text(bytes.begin(), bytes.end()), changed = text;
    size_t revision = changed.find("revision ");
    changed.replace(revision, changed.find('\n', revision) - revision, "revision 7");
    std::ofstream(file, std::ios::binary) << changed;
    editor.prefabs.folder.clear();  // read the library again, as a new session would
    open_project(editor, test.renderer, map);
    bool older = editor.log.status.find("placed from an older version") != std::string::npos;
    check(test, older && editor.project.inst.size() == objects,
          "a changed prefab file: reported (\"" + editor.log.status + "\"), every object kept");
    int changedCopies = update_out_of_date(editor, test.renderer);
    check(test,
          changedCopies == 0 && last_command(editor) == "Update linked copies" && prefab_link_report(editor).empty() &&
              editor.project.inst.size() == objects,
          "Update linked copies: the copies take the new revision, no object changes (" + editor.log.status + ")");
    std::error_code error;
    fs::rename(file, aside, error);
    editor.prefabs.folder.clear();
    open_project(editor, test.renderer, map);
    bool missing = editor.log.status.find("the prefab file is missing") != std::string::npos;
    check(test, missing && editor.project.inst.size() == objects,
          "a missing prefab file: reported (\"" + editor.log.status + "\"), every object kept");
    fs::rename(aside, file, error);
    std::ofstream(file, std::ios::binary) << text;
    editor.prefabs.folder.clear();
    open_project(editor, test.renderer, map);
}

static int run_hidden(const std::string& commandLine, const fs::path& folder, const fs::path& log) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE output = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = output;
    startup.hStdError = output;
    PROCESS_INFORMATION process{};
    std::wstring command = fs::u8path(commandLine).wstring();
    bool started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                  folder.c_str(), &startup, &process);
    DWORD code = (DWORD)-1;
    if (started) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    if (output != INVALID_HANDLE_VALUE)
        CloseHandle(output);
    return (int)code;
}
static bool has_editor_field(const bc::Node& node) {
    return std::any_of(node.kids.begin(), node.kids.end(),
                       [](const bc::Node& kid) { return is_editor_field(kid.name) || has_editor_field(kid); });
}
static int model_count(const bc::Node* objects, const std::string& model) {
    int count = 0;
    for (int index = 0; objects && index < (int)objects->kids.size(); index++)
        count += base_model(gets(&objects->kids[index], "model_name")) == model;
    return count;
}
static void test_bake(PrefabTest& test, const std::string& map, const fs::path& folder) {
    Editor& editor = test.editor;
    Settings& settings = editor.settings;
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder, error);
    auto quote = [](const fs::path& path) {
        return "\"" + path.u8string() + "\"";
    };
    std::string commandLine = python_command(settings) + " -I -B " + quote(settings.root / "tools" / "bake.py") +
                              " --game " +
                              quote(settings.game069) + " --overlay " + quote(settings.overlay) + " --archives " +
                              quote(folder / "archives") + " --cache " + quote(settings.root / "work");
    int code = run_hidden(commandLine, settings.root, folder / "bake.log");
    Vfs baked;
    std::string openError;
    std::vector<uint8_t> bytes;
    bool read = code == 0 && baked.open(folder / "archives", openError) &&
                baked.read("projects/" + map + "/client_project", bytes);
    bc::Node project;
    try {
        project = read ? bc::load(bytes) : bc::Node{};
    } catch (...) {
        read = false;
    }
    check(test, read, "baked by bake.py --archives (exit code " + std::to_string(code) + ") and read back");
    const bc::Node* visuals = project.get("render_visuals");
    const bc::Node* collisions = project.get("collision_objects");
    const bc::Node* savedVisuals = list_node(editor.project, L_VISUAL);
    bool same = visuals && collisions && visuals->kids.size() == savedVisuals->kids.size() &&
                collisions->kids.size() == list_node(editor.project, L_COLLISION)->kids.size() &&
                model_count(visuals, kAdded) == model_count(savedVisuals, kAdded);
    check(test, read && same && !has_editor_field(project),
          "the baked project holds every mesh and collision object of the saved map (" +
              std::to_string(model_count(visuals, kAdded)) + " of the added mesh) and no editor_ field");
}

// The overlay must be the test's own (it saves the map). The library and the bake go next to the overlay,
// not into the report's folder: their files hold new random guids.
int cli_prefab_test(Editor& editor, Renderer& renderer, UiState& ui, const CliArgs& args) {
    PrefabTest test{editor, renderer, ui};
    fs::path overlay = editor.settings.overlay;
    fs::path data = overlay.parent_path() / (overlay.filename().u8string() + "_prefabs");
    std::error_code error;
    fs::remove_all(data, error);
    editor.settings.workspaces = {Workspace{"offscreen check", editor.settings.game069.u8string(),
                                            editor.settings.game047.u8string(), "", data.u8string()}};
    editor.settings.wsOpen = 0;
    bool opened = args.vfsOk && open_project(editor, renderer, args.project);
    std::vector<Sel> selection = opened ? pick_selection(editor) : std::vector<Sel>{};
    check(test, opened && selection.size() == 3, "open " + args.project + ", 2 meshes with collision and a light");
    if (selection.size() == 3) {
        test_starter(test);
        test_save(test, selection);
        std::string plainGroup = test_place(test, position_of(editor.project, selection[0]));
        test_apply(test, plainGroup);
        test_unlink(test);
        test_reload(test, args.project);
        test_bake(test, args.project, overlay.parent_path() / (overlay.filename().u8string() + "_bake"));
    }
    test.report += test.ok ? "OK\n" : "FAIL\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(test.report.data(), 1, test.report.size(), file);
        fclose(file);
    }
    return test.ok ? 0 : 1;
}

// The biggest starter prefab (338 objects).
static const std::string kBenchPrefab = "Buildings/factory@42,160";

static double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
static std::string time_line(const std::string& what, double milliseconds) {
    char text[64];
    snprintf(text, sizeof text, ": %.1f ms\n", milliseconds);
    return "  " + what + text;
}
static std::string bench_place(Editor& editor, Renderer& renderer) {
    XMFLOAT3 middle{(editor.project.bmin.x + editor.project.bmax.x) / 2, 0,
                    (editor.project.bmin.z + editor.project.bmax.z) / 2};
    const float level[3] = {0, 0, 0};
    FrameTimes placing;
    for (int copy = 0; copy <= kCopies; copy++) {
        XMFLOAT3 at{middle.x + (copy - kCopies / 2) * 150.f, 0, middle.z};
        Hit ground = ground_below(editor, at.x, at.z, editor.project.bmax.y + 100);
        at.y = ground.inst >= 0 ? ground.point.y : 0;
        auto started = std::chrono::steady_clock::now();
        place_prefab(editor, renderer, kBenchPrefab, frame_at(at, level, 1), copy < kCopies, "Place prefab");
        placing.milliseconds.push_back(ms_since(started));
    }
    std::string report = time_line("the first linked copy placed (its models loaded)", placing.milliseconds[0]);
    report += time_line("the plain copy placed", placing.milliseconds.back());
    placing.milliseconds.erase(placing.milliseconds.begin());
    placing.milliseconds.pop_back();
    return report + placing.line("  the other linked copies placed");
}
static std::string bench_apply(Editor& editor, Renderer& renderer) {
    std::vector<CopyObject> first = linked_copies(editor.project, kBenchPrefab).begin()->second;
    for (const CopyObject& object : first)
        if (object.key == "2")
            select_only(editor, object.at);
    transform_sel(editor, renderer, {2, 0, 0}, 0, 1);
    auto started = std::chrono::steady_clock::now();
    apply_to_prefab(editor, renderer, sel_list(editor));
    std::string report = time_line("one object moved and applied: " + editor.log.status, ms_since(started));
    started = std::chrono::steady_clock::now();
    undo(editor, renderer);
    report += time_line("undo", ms_since(started));
    started = std::chrono::steady_clock::now();
    redo(editor, renderer);
    return report + time_line("redo", ms_since(started));
}

int cli_prefab_bench(Editor& editor, Renderer& renderer, UiState&, const CliArgs& args) {
    if (!args.vfsOk || !open_project(editor, renderer, args.project))
        return 2;
    fs::path data = args.out;
    data += "_prefabs";
    std::error_code error;
    fs::remove_all(data, error);
    editor.settings.workspaces = {Workspace{"offscreen check", editor.settings.game069.u8string(),
                                            editor.settings.game047.u8string(), "", data.u8string()}};
    editor.settings.wsOpen = 0;
    std::string report =
        "prefabs, map " + args.project + " (" + std::to_string(editor.project.inst.size()) + " objects)\n";
    auto started = std::chrono::steady_clock::now();
    PrefabLibrary* library = open_library(editor);
    report += time_line("starter library made (" + library->report + ")", ms_since(started));
    started = std::chrono::steady_clock::now();
    library->writer.wait();
    report += time_line("its files written by the writer thread meanwhile", ms_since(started));
    const PrefabEntry* entry = find_prefab(*library, kBenchPrefab);
    if (!entry)
        return 1;
    report += kBenchPrefab + ": " + std::to_string(entry->prefab.objects.size()) + " objects\n";
    report += bench_place(editor, renderer);
    report += bench_apply(editor, renderer);
    report += "map now: " + std::to_string(editor.project.inst.size()) + " objects\n";
    if (FILE* file = _wfopen(args.out.c_str(), L"wb")) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }
    return 0;
}
