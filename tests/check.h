// A minimal test harness: CHECK records a failure and carries on.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <vector>

namespace check {

struct Case {
    const char *name;
    void (*run)();
    bool serial;  // SERIAL_TEST: run in the part of its own that ctest runs with nothing beside it
};

inline std::vector<Case> &Cases() {
    static std::vector<Case> cases;
    return cases;
}

inline int &Failures() {
    static int failures = 0;
    return failures;
}

struct Register {
    Register(const char *name, void (*run)(), bool serial = false) { Cases().push_back({name, run, serial}); }
};

// Runs every test, or the part of them the arguments name, and says how many failed (runner.cpp).
// ANIMELOGON_TESTS=<text> runs only the tests whose names contain it.
int RunAll(int argc, char **argv);

}  // namespace check

#define TEST(name)                                        \
    static void name();                                   \
    static check::Register name##_register(#name, name);  \
    static void name()

// A test that must have the machine to itself: one that times what it waits for, or uses something
// every process on the machine shares. ctest runs these in a process of their own, with nothing beside it.
// Say beside it why it is one.
#define SERIAL_TEST(name)                                       \
    static void name();                                         \
    static check::Register name##_register(#name, name, true);  \
    static void name()

#define CHECK(expr)                                                                   \
    do {                                                                              \
        if (!(expr)) {                                                                \
            std::printf("  %s:%d: CHECK(%s)\n", __FILE__, __LINE__, #expr);           \
            ++check::Failures();                                                      \
        }                                                                             \
    } while (0)
