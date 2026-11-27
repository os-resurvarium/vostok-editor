#include "core/common.h"
#include "test.h"

namespace {
std::string text_of(const Vfs& vfs, const std::string& path, bool useOverlay = true) {
    std::vector<uint8_t> bytes;
    if (!vfs.read(path, bytes, useOverlay))
        return "";
    return std::string(bytes.begin(), bytes.end());
}
}  // namespace

TEST(vfs_reads_archives_newest_first) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    CHECK_EQ(err, std::string());
    CHECK_EQ(vfs.archiveFiles.size(), 2u);
    CHECK_EQ(text_of(vfs, "test/override.txt"), std::string("new\n"));
    CHECK_EQ(text_of(vfs, "test/only_old.txt"), std::string("kept\n"));
    CHECK_EQ(text_of(vfs, "test/only_new.txt"), std::string("added\n"));
    CHECK(vfs.exists("models/props/cover/plywood_01.model/settings"));
    CHECK(!vfs.exists("test/missing.txt"));
    std::vector<uint8_t> bytes;
    CHECK(!vfs.read("test/missing.txt", bytes));
    CHECK(!vfs.read("test", bytes));  // a folder is not a file
}

TEST(vfs_memory_then_overlay_then_archives) {
    Vfs vfs;
    std::string err;
    CHECK(vfs.open(test::fixture("game"), err));
    vfs.overlay = test::scratch();
    std::filesystem::create_directories(vfs.overlay / "test");
    std::ofstream(vfs.overlay / "test" / "override.txt", std::ios::binary) << "overlay\n";
    std::ofstream(vfs.overlay / "test" / "overlay_only.txt", std::ios::binary) << "mine\n";
    CHECK_EQ(text_of(vfs, "test/override.txt"), std::string("overlay\n"));
    CHECK_EQ(text_of(vfs, "test/override.txt", false), std::string("new\n"));  // the game's own copy
    CHECK(vfs.exists("test/overlay_only.txt"));
    vfs.mem["test/override.txt"] = {'m', 'e', 'm'};
    CHECK_EQ(text_of(vfs, "test/override.txt"), std::string("mem"));
    CHECK_EQ(text_of(vfs, "test/override.txt", false), std::string("new\n"));
    vfs.mem["test/new_in_memory.txt"] = {'x'};
    CHECK(vfs.exists("test/new_in_memory.txt"));
    vfs.reset();
    CHECK(vfs.archiveFiles.empty());
    CHECK(!vfs.exists("test/only_old.txt"));  // the archives are closed; the overlay folder stays
}

TEST(vfs_refuses_a_folder_without_archives) {
    Vfs vfs;
    std::string err;
    CHECK(!vfs.open(test::scratch(), err));
    CHECK(err.find("no resources.NN.db") != std::string::npos);
    CHECK(!vfs.open(test::scratch() / "does_not_exist", err));
}
