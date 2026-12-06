#pragma once

// Minimal shared test harness: each test binary is a plain executable that
// returns non-zero when any check fails, so CTest needs nothing else.

#include <cmath>
#include <cstdio>
#include <string>

namespace {

int g_failures = 0;
int g_checks = 0;

inline void section(const char* name) { std::printf("%s\n", name); }

inline void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL  %s\n", what.c_str());
    }
}

inline void check_near(double got, double want, double tol, const std::string& what) {
    ++g_checks;
    if (std::fabs(got - want) > tol) {
        ++g_failures;
        std::printf("  FAIL  %s (got %.6f, want %.6f)\n", what.c_str(), got, want);
    }
}

inline int finish(const char* suite) {
    std::printf("%s: %d/%d checks passed\n", suite, g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}

}  // namespace
