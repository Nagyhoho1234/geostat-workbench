// =============================================================================
//  tests/timing_budget.hpp — scalable wall-clock budgets for performance tests
// =============================================================================
//  Performance tests assert absolute budgets ("10M cells in < 200 ms") that hold
//  on a developer workstation but not on shared CI runners or under sanitizers.
//  GS_TIMING_BUDGET_SCALE (default 1) multiplies every budget, so local runs
//  stay strict while CI can relax them explicitly (see .github/workflows/ci.yml).
// =============================================================================
#pragma once

#include <cstdlib>
#include <string>

namespace gs_test {

[[nodiscard]] inline double timing_budget_scale() {
    static const double scale = [] {
        const char* env = std::getenv("GS_TIMING_BUDGET_SCALE");
        if (env == nullptr || *env == '\0') return 1.0;
        try {
            const double v = std::stod(std::string(env));
            return v >= 1.0 ? v : 1.0;
        } catch (...) {
            return 1.0;
        }
    }();
    return scale;
}

// Budget in the caller's unit, scaled for the current environment.
[[nodiscard]] inline double timing_budget(double nominal) {
    return nominal * timing_budget_scale();
}

}  // namespace gs_test
