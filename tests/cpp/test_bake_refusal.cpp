#include "core/common.h"
#include "project/bake.h"
#include "project/pipeline.h"
#include "test.h"

namespace {
// A bake that can start: every fact as it must be.
BakeFacts ready() {
    BakeFacts facts;
    facts.gameOpen = true;
    facts.mapOpen = true;
    facts.bakeTool = true;
    facts.playTool = true;
    facts.pythonFound = true;
    facts.python = "python";
    return facts;
}
bool says(const BakeRefusal& refusal, const char* words) {
    return refusal.reason.find(words) != std::string::npos;
}
}  // namespace

TEST(bake_and_play_start_when_nothing_is_missing) {
    CHECK(bake_refusal(ready(), false).reason.empty());
    CHECK(bake_refusal(ready(), true).reason.empty());
    CHECK(bake_refusal(ready(), true).fix == BakeFix::None);
}

TEST(each_refusal_names_its_reason_and_the_fix) {
    BakeFacts facts = ready();
    facts.gameOpen = false;
    CHECK(says(bake_refusal(facts, false), "No game folder is open"));
    CHECK(bake_refusal(facts, false).fix == BakeFix::GameFolders);
    facts = ready();
    facts.mapOpen = false;
    CHECK(says(bake_refusal(facts, false), "No map is open"));
    CHECK(bake_refusal(facts, false).fix == BakeFix::OpenProject);
    facts = ready();
    facts.runningTool = "Port level_08/day_tdm_v2";
    CHECK(says(bake_refusal(facts, false), "(Port level_08/day_tdm_v2)"));
    CHECK(bake_refusal(facts, false).fix == BakeFix::ShowLog);
    facts = ready();
    facts.bakeTool = false;
    CHECK(says(bake_refusal(facts, false), "tools\\bake.py"));
    CHECK(bake_refusal(facts, false).fix == BakeFix::Preferences);
    facts = ready();
    facts.pythonFound = false;
    facts.python = "py -3";
    CHECK(says(bake_refusal(facts, false), "Python was not found: the Python command set in Preferences > Advanced"));
    CHECK(says(bake_refusal(facts, false), "(\"py -3\")"));
    CHECK(bake_refusal(facts, false).fix == BakeFix::Preferences);
    facts.python.clear();
    CHECK(says(bake_refusal(facts, false), "The editor's own Python"));
    CHECK(bake_refusal(facts, true).play);
}

TEST(a_missing_play_tool_refuses_play_but_not_bake) {
    BakeFacts facts = ready();
    facts.playTool = false;
    CHECK(bake_refusal(facts, false).reason.empty());
    CHECK(says(bake_refusal(facts, true), "tools\\playtest.py"));
}

TEST(the_first_missing_fact_is_the_one_reported) {
    BakeFacts facts;  // nothing at all
    CHECK(says(bake_refusal(facts, true), "No game folder is open"));
    facts.gameOpen = true;
    CHECK(says(bake_refusal(facts, true), "No map is open"));
}

TEST(python_is_found_by_path_by_quoted_path_and_on_the_search_path) {
    std::filesystem::path program = test::scratch() / "python stand-in.exe";
    FILE* file = _wfopen(program.c_str(), L"wb");
    CHECK(file != nullptr);
    if (file)
        fclose(file);
    CHECK(python_found(program.u8string()));
    CHECK(python_found("\"" + program.u8string() + "\" -3"));
    CHECK(python_found("cmd /c"));  // the system folder holds cmd.exe
    CHECK(!python_found("no-such-python-vostok -3"));
    CHECK(!python_found(""));
}

TEST(a_python_under_windows_apps_never_counts) {
    std::filesystem::path folder = test::scratch() / "Microsoft" / "WindowsApps";
    std::filesystem::create_directories(folder);
    std::filesystem::path stub = folder / "python.exe";
    FILE* file = _wfopen(stub.c_str(), L"wb");
    CHECK(file != nullptr);
    if (file)
        fclose(file);
    CHECK(!python_found(stub.u8string()));
    CHECK(pick_python("", stub, python_found) != "\"" + stub.u8string() + "\"");
}
