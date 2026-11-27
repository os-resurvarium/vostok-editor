#include "test.h"
#include <cstdio>
#include <exception>
#include <fstream>

namespace {
int g_failures = 0;
std::string g_current;
std::filesystem::path scratch_root() {
    return std::filesystem::temp_directory_path() / "VostokTests";
}
}  // namespace

namespace test {
std::vector<Case>& cases() {
    static std::vector<Case> list;
    return list;
}
void fail(const char* file, int line, const std::string& what) {
    std::printf("FAILED  %s  %s(%d): %s\n", g_current.c_str(), std::filesystem::path(file).filename().string().c_str(),
                line, what.c_str());
    g_failures++;
}
std::filesystem::path fixture(const std::string& name) {
    return std::filesystem::u8path(VOSTOK_TEST_FIXTURES) / std::filesystem::u8path(name);
}
std::filesystem::path scratch() {
    std::filesystem::path folder = scratch_root() / g_current;
    std::filesystem::create_directories(folder);
    return folder;
}
std::vector<uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
}  // namespace test

int main(int argc, char** argv) {
    std::string filter = argc > 1 ? argv[1] : "";
    std::error_code ignored;
    std::filesystem::remove_all(scratch_root(), ignored);
    int ran = 0;
    for (const test::Case& entry : test::cases()) {
        if (std::string(entry.name).find(filter) == std::string::npos)
            continue;
        g_current = entry.name;
        ran++;
        try {
            entry.run();
        } catch (const std::exception& error) {
            test::fail(__FILE__, __LINE__, std::string("exception: ") + error.what());
        }
    }
    std::filesystem::remove_all(scratch_root(), ignored);
    std::printf("%s: %d tests, %d failed checks\n", g_failures ? "FAILED" : "OK", ran, g_failures);
    return g_failures ? 1 : 0;
}
