#pragma once
// =============================================================================
//  gw_engines/src/gs/powell.hpp — bounded Powell minimiser (new code, WS7a)
// =============================================================================
//  Gridding Studio's Powell/Brent routine (variogram_autofit.cpp) is not
//  separable from its polar-grid objective (anonymous namespace, cell-based
//  objective), so the generic fitter uses this small re-implementation of the
//  same method (plan §5: "else a new small Powell"): Powell's conjugate
//  direction set with Brent line minimisation, each parameter boxed to
//  [lower, upper] (line searches are restricted to the feasible segment).

#include <cstddef>
#include <functional>
#include <vector>

namespace gw::engines::gsadapt {

struct PowellOptions {
    int max_iterations = 500;
    double tolerance = 1e-8;           // relative decrease of f per iteration
    int brent_max_iterations = 100;
    double brent_tolerance = 1e-6;
};

struct PowellResult {
    std::vector<double> x;
    double f = 0.0;
    int iterations = 0;
    int evaluations = 0;
    bool converged = false;
    bool cancelled = false;
};

// f must return a finite value (large for infeasible points). `cancel` is
// polled once per line search; returning true stops with cancelled = true.
PowellResult powell_minimize(const std::function<double(const std::vector<double>&)>& f,
                             std::vector<double> x0, const std::vector<double>& lower,
                             const std::vector<double>& upper, const PowellOptions& opt,
                             const std::function<bool()>& cancel = {});

}  // namespace gw::engines::gsadapt
