#pragma once
// test_framework.hpp — test macro shim.
//
// Default: a tiny bundled framework exposing the Catch2 macros the tests use
// (TEST_CASE / REQUIRE / CHECK / REQUIRE_FALSE / REQUIRE_THROWS_AS), so a
// fresh clone builds and tests fully offline with zero dependencies.
//
// Configure with -DLOB_USE_CATCH2=ON to fetch and use real Catch2 v3 instead
// (identical test sources; only this header switches).

#if defined(LOB_USE_CATCH2)

#include <catch2/catch_test_macros.hpp>

#else

#include <cstdio>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace minitest {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

struct RequireFailed : std::exception {};

struct State {
    static inline int checks = 0;
    static inline int failures = 0;
    static inline const char* current = "";
};

inline void report(bool ok, const char* expr, const char* file, int line, bool fatal) {
    ++State::checks;
    if (ok) return;
    ++State::failures;
    std::fprintf(stderr, "FAILED: %s\n  at %s:%d\n  in test: %s\n", expr, file, line,
                 State::current);
    if (fatal) throw RequireFailed{};
}

inline int run_all() {
    int failed_tests = 0;
    for (const auto& t : registry()) {
        State::current = t.name;
        const int before = State::failures;
        try {
            t.fn();
        } catch (const RequireFailed&) {
            // already reported
        } catch (const std::exception& e) {
            ++State::failures;
            std::fprintf(stderr, "FAILED: unexpected exception \"%s\"\n  in test: %s\n",
                         e.what(), t.name);
        }
        if (State::failures != before) ++failed_tests;
    }
    std::printf("%zu test cases, %d assertions, %d failures\n", registry().size(),
                State::checks, State::failures);
    return failed_tests == 0 ? 0 : 1;
}

} // namespace minitest

#define MINITEST_CONCAT2(a, b) a##b
#define MINITEST_CONCAT(a, b) MINITEST_CONCAT2(a, b)

#define TEST_CASE(...)                                                          \
    static void MINITEST_CONCAT(minitest_fn_, __LINE__)();                      \
    static minitest::Registrar MINITEST_CONCAT(minitest_reg_, __LINE__)(        \
        MINITEST_FIRST(__VA_ARGS__), &MINITEST_CONCAT(minitest_fn_, __LINE__)); \
    static void MINITEST_CONCAT(minitest_fn_, __LINE__)()

#define MINITEST_FIRST(first, ...) first

// Variadic so expressions containing commas (e.g. brace-init lists) work.
#define REQUIRE(...) \
    minitest::report(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __FILE__, __LINE__, true)
#define CHECK(...) \
    minitest::report(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __FILE__, __LINE__, false)
#define REQUIRE_FALSE(...) \
    minitest::report(!static_cast<bool>((__VA_ARGS__)), "!(" #__VA_ARGS__ ")", __FILE__, __LINE__, true)
#define REQUIRE_THROWS_AS(expr, extype)                                             \
    do {                                                                            \
        bool minitest_thrown = false;                                               \
        try {                                                                       \
            (void)(expr);                                                           \
        } catch (const extype&) {                                                   \
            minitest_thrown = true;                                                 \
        } catch (...) {}                                                            \
        minitest::report(minitest_thrown, #expr " throws " #extype, __FILE__,       \
                         __LINE__, true);                                           \
    } while (0)

#endif // LOB_USE_CATCH2
