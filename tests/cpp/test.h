// A minimal test runner: TEST(name) defines a test; a failed CHECK* is reported and the test goes on.
#pragma once
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace test {
struct Case {
    const char* name;
    void (*run)();
};

std::vector<Case>& cases();
void fail(const char* file, int line, const std::string& what);
std::filesystem::path fixture(const std::string& name);
std::filesystem::path scratch();
std::vector<uint8_t> read_file(const std::filesystem::path& path);

struct Register {
    Register(const char* name, void (*run)()) {
        cases().push_back({name, run});
    }
};

// Integers print as numbers, also 8-bit ones that a stream would print as characters.
template <class Value> std::string show(const Value& value) {
    std::ostringstream text;
    if constexpr (std::is_integral_v<Value>)
        text << (long long)value;
    else
        text << value;
    return text.str();
}
inline std::string show(const std::string& value) {
    return '"' + value + '"';
}

template <class Actual, class Expected>
void check_eq(const Actual& actual, const Expected& expected, const char* actualText, const char* expectedText,
              const char* file, int line) {
    bool equal;
    if constexpr (std::is_integral_v<Actual> && std::is_integral_v<Expected>)
        equal = (long long)actual == (long long)expected;
    else
        equal = actual == expected;
    if (!equal)
        fail(file, line,
             std::string(actualText) + " == " + expectedText + " (got " + show(actual) + ", expected " +
                 show(expected) + ")");
}

inline void check_near(double actual, double expected, double tolerance, const char* actualText, const char* file,
                       int line) {
    if (!(std::fabs(actual - expected) <= tolerance))
        fail(file, line,
             std::string(actualText) + " near " + show(expected) + " (got " + show(actual) + ", tolerance " +
                 show(tolerance) + ")");
}
}  // namespace test

#define TEST(name)                                                                                                     \
    static void test_##name();                                                                                         \
    static const test::Register register_##name(#name, test_##name);                                                   \
    static void test_##name()
#define CHECK(condition) ((condition) ? (void)0 : test::fail(__FILE__, __LINE__, #condition))
#define CHECK_EQ(actual, expected) test::check_eq((actual), (expected), #actual, #expected, __FILE__, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance)                                                                        \
    test::check_near((actual), (expected), (tolerance), #actual, __FILE__, __LINE__)
