// =============================================================================
//  tests/timing_budget.hpp — scalable wall-clock budgets for performance tests
// =============================================================================
//  Performance tests assert absolute budgets ("10M cells in < 200 ms") that hold
//  on a developer workstation but not on shared CI runners or under sanitizers.
//  GS_TIMING_BUDGET_SCALE (default 1) multiplies every budget, so local runs
//  stay strict while CI can relax them explicitly (see .github/workflows/ci.yml).
// =============================================================================
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>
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

// GW-ADAPT (m11): load-tolerant timing. A single wall-clock sample fails when
// another build or test run shares the machine (seen with the Linux build in
// WSL beside ctest -j). load_tolerant_timing runs a workload `reps` times and keeps the
// fastest run, the sample least disturbed by other processes. A performance
// test then passes when either
//   * the fastest run is within the absolute budget (idle machine), or
//   * it is within `max_ratio` x the fastest run of a reference workload that
//     does the same job the plain way (a native loop, a serial loop), measured
//     interleaved with it, so that both see the same load.
// The second rule keeps the test meaningful under load: the evaluator must
// stay within a fixed factor of the plain code, whatever the machine is doing.
// GS_TIMING_BUDGET_SCALE scales both limits.
template <typename F>
[[nodiscard]] double run_ms(F&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

struct LoadTolerantTiming {
    double best_ms = std::numeric_limits<double>::infinity();
    double reference_ms = std::numeric_limits<double>::infinity();
    double budget_ms = 0.0;
    double ratio_limit_ms = 0.0;
    [[nodiscard]] bool ok() const { return best_ms < budget_ms || best_ms < ratio_limit_ms; }
};

template <typename F, typename R>
[[nodiscard]] LoadTolerantTiming load_tolerant_timing(double nominal_ms, double max_ratio, int reps, F&& measured,
                                                      R&& reference) {
    LoadTolerantTiming t;
    for (int i = 0; i < reps; ++i) {
        t.best_ms = std::min(t.best_ms, run_ms(measured));
        t.reference_ms = std::min(t.reference_ms, run_ms(reference));
    }
    t.budget_ms = timing_budget(nominal_ms);
    t.ratio_limit_ms = timing_budget(max_ratio * t.reference_ms);
    return t;
}

}  // namespace gs_test
