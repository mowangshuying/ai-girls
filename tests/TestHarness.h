#pragma once

#include <cstdarg>
#include <cstdio>

// Minimal assertion harness for the ai-girls unit suites.
//
// Deliberately NOT Qt Test: everything under test in this repository is a pure
// function (semantic table lookups, date window maths, geometry checks, cooldown
// predicates), so none of it needs signals, slots, data tables or an event loop.
// Skipping Qt Test also keeps Qt6::Test off the test binary, which keeps the
// whole suite linkable against Qt6::Core alone.
//
// Semantics that later phases depend on:
//   - check() never aborts. One run reports every failure, not just the first.
//   - skip() counts, it does NOT pass. A suite that skips everything still
//     produces zero failures, which is exactly how a green run can be fake;
//     tests/main.cpp therefore gates on the assertion total, not on the
//     failure count alone.
//   - The counters are function-local statics behind inline functions, so one
//     process shares them across every translation unit without an extra
//     definition file.
//
// Canonical style for new suites: the CHECK / CHECK_MSG macros below, because
// they pass __FILE__ and __LINE__ and a failure therefore says where it came
// from. The two-argument call form of check() exists (file and line default)
// so a suite written against the reference harness in lite-harness compiles
// unchanged; prefer the macros when writing anything new.
namespace TestHarness {

inline int& passCount()
{
    static int n = 0;
    return n;
}

inline int& failCount()
{
    static int n = 0;
    return n;
}

inline int& skipCount()
{
    static int n = 0;
    return n;
}

inline void check(bool ok, const char* what, const char* file = "unknown", int line = 0)
{
    if (ok) {
        ++passCount();
        return;
    }
    ++failCount();
    std::printf("  FAIL: %s\n        at %s:%d\n", what, file, line);
}

// Format strings carry their own trailing newline; skip() adds none.
inline void skipf(const char* fmt, ...)
{
    ++skipCount();
    std::printf("  SKIP: ");
    va_list args;
    va_start(args, fmt);
    std::vprintf(fmt, args);
    va_end(args);
}

} // namespace TestHarness

// Short alias, so a suite body reads as `tst::failCount()` or `TestHarness::`
// without the two spellings drifting into separate counters.
namespace tst = TestHarness;

#define CHECK(cond) ::TestHarness::check((cond), #cond, __FILE__, __LINE__)
#define CHECK_MSG(cond, msg) ::TestHarness::check((cond), (msg), __FILE__, __LINE__)
#define CHECK_EQ(lhs, rhs) ::TestHarness::check((lhs) == (rhs), #lhs " == " #rhs, __FILE__, __LINE__)
#define CHECK_NE(lhs, rhs) ::TestHarness::check((lhs) != (rhs), #lhs " != " #rhs, __FILE__, __LINE__)
#define CHECK_LT(lhs, rhs) ::TestHarness::check((lhs) < (rhs), #lhs " < " #rhs, __FILE__, __LINE__)
#define CHECK_GE(lhs, rhs) ::TestHarness::check((lhs) >= (rhs), #lhs " >= " #rhs, __FILE__, __LINE__)
