// =============================================================================
//  gs_gridding/variogram_autofit.cpp — Task T-037 implementation:
//  Cressie WLS / L1 / Default variogram objectives and a derivative-free
//  Powell optimizer with bounded Brent line searches, parameter bounds and
//  freeze support, and live cancellation through gs::core::JobContext.
// =============================================================================

#include "variogram_autofit.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>
#include <span>
#include <vector>

namespace gs::gridding {

namespace {

using gs::core::ErrorCode;
using gs::core::JobContext;
using gs::core::Result;

constexpr double kHugePenalty = 1e30;
constexpr double kPhase = 0.3819660112501051;  // (3 - sqrt(5)) / 2

struct CellSample {
    double dx{0.0};   // mean_radius * cos(mean_angle)
    double dy{0.0};   // mean_radius * sin(mean_angle)
    double gamma_hat{0.0};
    double count{0.0};  // N_j (as double)
    double sqrt_count{0.0};
};

// Select the populated cells used by the fit (radius > 0 and within D_max).
std::vector<CellSample> select_cells(const PolarVariogramGrid& grid, double max_distance,
                                     VariogramEstimator estimator) {
    std::vector<CellSample> out;
    const auto cells = grid.populated_cells();
    out.reserve(cells.size());
    for (const auto& c : cells) {
        if (c.count == 0) continue;
        const double r = c.mean_radius;
        if (!(r > 0.0) || !std::isfinite(r)) continue;
        if (max_distance > 0.0 && r > max_distance) continue;
        const double ang = c.mean_angle_deg * (3.141592653589793238462643383279502884 / 180.0);
        CellSample s;
        s.dx = r * std::cos(ang);
        s.dy = r * std::sin(ang);
        s.gamma_hat = c.value(estimator);
        s.count = static_cast<double>(c.count);
        s.sqrt_count = std::sqrt(s.count);
        if (!std::isfinite(s.gamma_hat)) continue;
        out.push_back(s);
    }
    return out;
}

// Canonical parameter layout flags per parameter.
struct ParamSlot {
    bool is_nugget{false};
    std::size_t component{0};
    enum class Kind { Nugget, NuggetError, Scale, Range, Power, Ratio, Angle } kind{Kind::Nugget};
};

std::vector<ParamSlot> build_layout(const VariogramModel& model,
                                    bool include_nugget_error = false) {
    std::vector<ParamSlot> layout;
    layout.push_back(ParamSlot{true, 0, ParamSlot::Kind::Nugget});
    if (include_nugget_error) {
        layout.push_back(ParamSlot{true, 0, ParamSlot::Kind::NuggetError});
    }
    for (std::size_t i = 0; i < model.components.size(); ++i) {
        const auto& c = model.components[i];
        layout.push_back(ParamSlot{false, i, ParamSlot::Kind::Scale});
        if (c.type == VariogramModelType::Nugget) continue;
        layout.push_back(ParamSlot{false, i, ParamSlot::Kind::Range});
        if (c.type == VariogramModelType::Power) {
            layout.push_back(ParamSlot{false, i, ParamSlot::Kind::Power});
        }
        layout.push_back(ParamSlot{false, i, ParamSlot::Kind::Ratio});
        layout.push_back(ParamSlot{false, i, ParamSlot::Kind::Angle});
    }
    return layout;
}

std::string param_name(const VariogramModel& model, const ParamSlot& slot) {
    if (slot.kind == ParamSlot::Kind::Nugget) return "nugget";
    if (slot.kind == ParamSlot::Kind::NuggetError) return "nugget_error";
    const auto prefix = "component[" + std::to_string(slot.component) + "].";
    switch (slot.kind) {
        case ParamSlot::Kind::Scale: return prefix + "scale";
        case ParamSlot::Kind::Range: return prefix + "range";
        case ParamSlot::Kind::Power: return prefix + "power";
        case ParamSlot::Kind::Ratio: return prefix + "ratio";
        case ParamSlot::Kind::Angle: return prefix + "angle";
        case ParamSlot::Kind::Nugget:
        case ParamSlot::Kind::NuggetError: break;
    }
    (void)model;
    return prefix + "unknown";
}

double slot_value(const VariogramModel& model, const ParamSlot& slot) {
    if (slot.kind == ParamSlot::Kind::Nugget) return model.nugget_micro;
    if (slot.kind == ParamSlot::Kind::NuggetError) return model.nugget_error;
    const auto& c = model.components[slot.component];
    switch (slot.kind) {
        case ParamSlot::Kind::Scale: return c.scale;
        case ParamSlot::Kind::Range: return c.range;
        case ParamSlot::Kind::Power: return c.power;
        case ParamSlot::Kind::Ratio: return c.anisotropy.ratio;
        case ParamSlot::Kind::Angle: return c.anisotropy.angle_degrees;
        case ParamSlot::Kind::Nugget:
        case ParamSlot::Kind::NuggetError: break;
    }
    return 0.0;
}

double slot_bound(const ParamSlot& slot, bool lower) {
    switch (slot.kind) {
        case ParamSlot::Kind::Nugget:
        case ParamSlot::Kind::NuggetError:
        case ParamSlot::Kind::Scale: return lower ? 0.0 : std::numeric_limits<double>::infinity();
        case ParamSlot::Kind::Range: return lower ? 1e-9 : std::numeric_limits<double>::infinity();
        case ParamSlot::Kind::Power: return lower ? 1e-6 : (2.0 - 1e-6);
        case ParamSlot::Kind::Ratio: return lower ? 1.0 : 1e6;
        case ParamSlot::Kind::Angle: return lower ? 0.0 : 180.0;
    }
    return lower ? 0.0 : 1.0;
}

// Check one parameter's domain (used by model_from_parameters).
Result<void> check_domain(const ParamSlot& slot, double v) {
    if (!std::isfinite(v)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: non-finite parameter value");
    }
    switch (slot.kind) {
        case ParamSlot::Kind::Nugget:
        case ParamSlot::Kind::NuggetError:
        case ParamSlot::Kind::Scale:
            if (v < 0.0) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: nugget/scale must be >= 0");
            }
            break;
        case ParamSlot::Kind::Range:
            if (!(v > 0.0)) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: range must be > 0");
            }
            break;
        case ParamSlot::Kind::Power:
            if (!(v > 0.0 && v < 2.0)) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: power must be in (0, 2)");
            }
            break;
        case ParamSlot::Kind::Ratio:
            if (!(v >= 1.0)) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: anisotropy ratio must be >= 1");
            }
            break;
        case ParamSlot::Kind::Angle:
            break;
    }
    return gs::core::ok_result();
}

// Validate bounds and clamp values; returns error message on malformed bounds.
Result<void> normalize_parameters(const VariogramModel& model,
                                  std::vector<AutoFitParameter>& params,
                                  bool include_nugget_error = false) {
    const auto layout = build_layout(model, include_nugget_error);
    if (params.size() != layout.size()) {
        return gs::core::make_error(
            ErrorCode::InvalidArgument,
            "autofit: parameter count does not match model layout",
            "expected " + std::to_string(layout.size()) + ", got " +
                std::to_string(params.size()));
    }
    for (std::size_t i = 0; i < params.size(); ++i) {
        auto& p = params[i];
        if (p.name.empty()) p.name = param_name(model, layout[i]);
        if (!std::isfinite(p.min) || !std::isfinite(p.max) || !std::isfinite(p.value)) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                             "autofit: non-finite parameter/bound: " + p.name);
        }
        if (p.min > p.max) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                             "autofit: parameter min > max: " + p.name);
        }
        // Domain check of the bounds themselves.
        auto r = check_domain(layout[i], p.min);
        if (!r) return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: illegal lower bound for " + p.name);
        r = check_domain(layout[i], p.max);
        if (!r) return gs::core::make_error(ErrorCode::InvalidArgument,
                                                 "autofit: illegal upper bound for " + p.name);
        // Refine to the model domain (e.g. ratio >= 1, power in (0,2)).
        const double dlo = slot_bound(layout[i], true);
        const double dhi = slot_bound(layout[i], false);
        p.min = std::max(p.min, dlo);
        p.max = std::min(p.max, dhi);
        if (p.min > p.max) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                             "autofit: empty parameter domain: " + p.name);
        }
        p.value = std::clamp(p.value, p.min, p.max);
    }
    return gs::core::ok_result();
}

VariogramModel build_model(const VariogramModel& base, const std::vector<ParamSlot>& layout,
                           const std::vector<double>& values) {
    VariogramModel m = base;
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto& s = layout[i];
        const double v = values[i];
        if (s.kind == ParamSlot::Kind::Nugget) {
            m.nugget_micro = v;
            continue;
        }
        if (s.kind == ParamSlot::Kind::NuggetError) {
            m.nugget_error = v;
            continue;
        }
        auto& c = m.components[s.component];
        switch (s.kind) {
            case ParamSlot::Kind::Scale: c.scale = v; break;
            case ParamSlot::Kind::Range: c.range = v; break;
            case ParamSlot::Kind::Power: c.power = v; break;
            case ParamSlot::Kind::Ratio: c.anisotropy.ratio = v; break;
            case ParamSlot::Kind::Angle: c.anisotropy.angle_degrees = v; break;
            case ParamSlot::Kind::Nugget:
            case ParamSlot::Kind::NuggetError: break;
        }
    }
    return m;
}

// Objective evaluation context shared by Powell and Brent.
// Reuses a scratch VariogramModel to avoid per-evaluation heap allocations.
struct Objective {
    const std::vector<CellSample>* cells{nullptr};
    AutoFitObjective kind{AutoFitObjective::CressieWLS};
    VariogramEstimator estimator{VariogramEstimator::Classical};
    mutable VariogramModel scratch_model{};
    const std::vector<ParamSlot>* layout{nullptr};
    int* evaluations{nullptr};
    const JobContext* ctx{nullptr};

    void update_model(const std::vector<double>& values) const noexcept {
        for (std::size_t i = 0; i < layout->size(); ++i) {
            const auto& s = (*layout)[i];
            const double v = values[i];
            if (s.kind == ParamSlot::Kind::Nugget) {
                scratch_model.nugget_micro = v;
                continue;
            }
            if (s.kind == ParamSlot::Kind::NuggetError) {
                scratch_model.nugget_error = v;
                continue;
            }
            auto& c = scratch_model.components[s.component];
            switch (s.kind) {
                case ParamSlot::Kind::Scale: c.scale = v; break;
                case ParamSlot::Kind::Range: c.range = v; break;
                case ParamSlot::Kind::Power: c.power = v; break;
                case ParamSlot::Kind::Ratio: c.anisotropy.ratio = v; break;
                case ParamSlot::Kind::Angle: c.anisotropy.angle_degrees = v; break;
                case ParamSlot::Kind::Nugget:
                case ParamSlot::Kind::NuggetError: break;
            }
        }
    }

    // Returns the objective value; sets *cancelled and returns a huge value
    // when the JobContext has been cancelled.
    double operator()(const std::vector<double>& values, bool* cancelled) const {
        if (ctx != nullptr && ctx->is_cancelled()) {
            if (cancelled) *cancelled = true;
            return kHugePenalty;
        }
        update_model(values);
        if (evaluations) ++(*evaluations);

        const double sill = scratch_model.total_sill();
        const bool is_cov = (estimator == VariogramEstimator::Covariance);
        const bool is_corr = (estimator == VariogramEstimator::Correlation);
        if (is_corr && !(sill > 1e-12)) {
            return kHugePenalty;
        }

        double phi = 0.0;
        for (const auto& c : *cells) {
            const double gamma = scratch_model.evaluate(c.dx, c.dy);
            double pred = gamma;
            if (is_cov) {
                pred = sill - gamma;
            } else if (is_corr) {
                pred = 1.0 - gamma / sill;
            }
            switch (kind) {
                case AutoFitObjective::Default: {
                    const double d = c.gamma_hat - pred;
                    phi += d * d;
                    break;
                }
                case AutoFitObjective::CressieWLS: {
                    if (is_cov || is_corr) {
                        // C(h) and rho(h) can legitimately be 0 or negative beyond range;
                        // weight by N_j / scale^2 using the corresponding semivariogram scale.
                        const double scale = is_corr
                            ? std::max(gamma / sill, 1e-6)
                            : std::max(gamma, 1e-6);
                        const double r = (c.gamma_hat - pred) / scale;
                        phi += c.count * r * r;
                    } else if (!(pred > 1e-12)) {
                        // Model value at/near zero: Cressie ratio undefined.
                        phi += kHugePenalty;
                    } else {
                        const double r = (c.gamma_hat - pred) / pred;
                        phi += c.count * r * r;
                    }
                    break;
                }
                case AutoFitObjective::L1: {
                    phi += c.sqrt_count * std::abs(c.gamma_hat - pred);
                    break;
                }
            }
            if (!std::isfinite(phi) || phi > kHugePenalty) {
                phi = kHugePenalty;
                break;
            }
        }
        return phi;
    }
};

// Bounded Brent 1D minimization of h(t) on [a, b] (a <= b).
// Optionally seeds with a known point (t_init, f_init) inside [a, b] and, when
// `scan_samples >= 3`, performs a uniform coarse scan first to bracket the
// global minimum on non-convex/periodic slices (e.g. anisotropy angle).
template <typename Fn>
double brent_bounded(Fn&& h, double a, double b, double t_init, double f_init,
                     double tol, int max_iter, int scan_samples,
                     const JobContext* ctx, bool* cancelled, double* fbest) {
    if (b < a) std::swap(a, b);
    double best_t = std::clamp(t_init, a, b);
    double best_f = (best_t == t_init && std::isfinite(f_init)) ? f_init : kHugePenalty;

    if (b - a <= 0.0) {
        if (best_f == kHugePenalty) {
            best_f = h(a);
            best_t = a;
        }
        *fbest = best_f;
        return best_t;
    }

    const double eps_tol = 1e-12 * (1.0 + std::abs(a) + std::abs(b));

    double x = 0.0;
    double fx = 0.0;

    if (scan_samples >= 3) {
        // Uniform scan over [a, b] to isolate the best basin.
        const int n_pts = scan_samples;
        const double step = (b - a) / static_cast<double>(n_pts - 1);
        int ibest = -1;
        double scan_best_t = best_t;
        double scan_best_f = best_f;
        for (int k = 0; k < n_pts; ++k) {
            if (ctx != nullptr && ctx->is_cancelled()) {
                if (cancelled) *cancelled = true;
                *fbest = scan_best_f;
                return scan_best_t;
            }
            const double tk = (k == n_pts - 1) ? b : (a + static_cast<double>(k) * step);
            const double fk = (std::abs(tk - t_init) == 0.0 && std::isfinite(f_init)) ? f_init : h(tk);
            if (cancelled && *cancelled) {
                *fbest = scan_best_f;
                return scan_best_t;
            }
            if (fk < scan_best_f) {
                scan_best_f = fk;
                scan_best_t = tk;
                ibest = k;
            }
        }
        best_t = scan_best_t;
        best_f = scan_best_f;
        if (ibest >= 0) {
            const double a0 = a;
            const double b0 = b;
            const int klo = std::max(0, ibest - 1);
            const int khi = std::min(n_pts - 1, ibest + 1);
            a = (klo == 0) ? a0 : (a0 + static_cast<double>(klo) * step);
            b = (khi == n_pts - 1) ? b0 : (a0 + static_cast<double>(khi) * step);
            x = scan_best_t;
            fx = scan_best_f;
        } else {
            // Known t_init beat every scan sample; bracket around t_init.
            a = std::max(a, t_init - step);
            b = std::min(b, t_init + step);
            x = t_init;
            fx = f_init;
        }
    } else if (t_init > a + eps_tol && t_init < b - eps_tol && std::isfinite(f_init)) {
        x = t_init;
        fx = f_init;
    } else {
        x = a + kPhase * (b - a);
        fx = h(x);
        if (cancelled && *cancelled) { *fbest = best_f; return best_t; }
        if (fx < best_f) { best_f = fx; best_t = x; }
    }

    double w = x;
    double v = x;
    double fw = fx;
    double fv = fx;
    double d = 0.0;
    double e = 0.0;

    for (int iter = 0; iter < max_iter; ++iter) {
        if (ctx != nullptr && ctx->is_cancelled()) {
            if (cancelled) *cancelled = true;
            break;
        }
        const double xm = 0.5 * (a + b);
        const double tol1 = tol * std::abs(x) + eps_tol;
        const double tol2 = 2.0 * tol1;
        if (std::abs(x - xm) <= tol2 - 0.5 * (b - a)) break;

        bool golden = true;
        if (std::abs(e) > tol1) {
            const double r = (x - w) * (fx - fv);
            double q = (x - v) * (fx - fw);
            double p = (x - v) * q - (x - w) * r;
            q = 2.0 * (q - r);
            if (q > 0.0) p = -p;
            q = std::abs(q);
            const double etemp = e;
            e = d;
            if (std::abs(p) < std::abs(0.5 * q * etemp) && p > q * (a - x) &&
                p < q * (b - x)) {
                d = p / q;
                const double u = x + d;
                if (u - a < tol2 || b - u < tol2) d = (x < xm) ? tol1 : -tol1;
                golden = false;
            }
        }
        if (golden) {
            e = (x >= xm) ? (a - x) : (b - x);
            d = kPhase * e;
        }
        double u = 0.0;
        if (std::abs(d) >= tol1) {
            u = x + d;
        } else {
            u = x + ((d >= 0.0) ? tol1 : -tol1);
        }
        u = std::clamp(u, a, b);
        const double fu = h(u);
        if (cancelled && *cancelled) break;

        if (fu < best_f) { best_f = fu; best_t = u; }

        if (fu <= fx) {
            if (u >= x) a = x; else b = x;
            v = w; fv = fw;
            w = x; fw = fx;
            x = u; fx = fu;
        } else {
            if (u < x) a = u; else b = u;
            if (fu <= fw || w == x) {
                v = w; fv = fw;
                w = u; fw = fu;
            } else if (fu <= fv || v == x || v == w) {
                v = u; fv = fu;
            }
        }
    }

    // Check bracket endpoints so boundary-active parameters (e.g. nugget=0,
    // ratio=1) are located accurately.
    if (!(cancelled && *cancelled)) {
        const double fa = h(a);
        if (!(cancelled && *cancelled) && fa < best_f) { best_f = fa; best_t = a; }
    }
    if (!(cancelled && *cancelled)) {
        const double fb = h(b);
        if (!(cancelled && *cancelled) && fb < best_f) { best_f = fb; best_t = b; }
    }
    *fbest = best_f;
    return best_t;
}

}  // namespace

// --- default_autofit_parameters ---------------------------------------------------
std::vector<AutoFitParameter>
default_autofit_parameters(const PolarVariogramGrid& grid, const VariogramModel& model,
                           double max_distance, VariogramEstimator estimator,
                           bool include_nugget_error) {
    const auto layout = build_layout(model, include_nugget_error);
    std::vector<AutoFitParameter> params(layout.size());

    const auto cells = select_cells(grid, max_distance, estimator);
    double dmax = 0.0;
    double gmax = 0.0;
    for (const auto& c : cells) {
        dmax = std::max(dmax, std::hypot(c.dx, c.dy));
        gmax = std::max(gmax, std::abs(c.gamma_hat));
    }
    if (dmax <= 0.0) dmax = grid.max_observed_radius() > 0.0 ? grid.max_observed_radius() : 1.0;
    double sill_hi = std::max(4.0 * gmax, 1e-6);
    if (estimator == VariogramEstimator::Covariance ||
        estimator == VariogramEstimator::Correlation) {
        sill_hi = std::max({sill_hi, 4.0 * std::max(grid.global_variance(), 0.0),
                            2.0 * model.total_sill(), 1e-6});
    }

    for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto& s = layout[i];
        AutoFitParameter p;
        p.name = param_name(model, s);
        p.value = slot_value(model, s);
        switch (s.kind) {
            case ParamSlot::Kind::Nugget:
            case ParamSlot::Kind::NuggetError:
            case ParamSlot::Kind::Scale:
                p.min = 0.0;
                p.max = sill_hi;
                break;
            case ParamSlot::Kind::Range:
                p.min = 1e-4 * dmax;
                p.max = 2.0 * dmax;
                break;
            case ParamSlot::Kind::Power:
                p.min = 0.01;
                p.max = 1.99;
                break;
            case ParamSlot::Kind::Ratio:
                p.min = 1.0;
                p.max = 10.0;
                break;
            case ParamSlot::Kind::Angle:
                p.min = 0.0;
                p.max = 180.0;
                break;
        }
        if (p.value < p.min) p.value = p.min;
        if (p.value > p.max) p.value = p.max;
        params[i] = std::move(p);
    }
    return params;
}

// --- evaluate_autofit_objective ----------------------------------------------------
Result<double> evaluate_autofit_objective(const PolarVariogramGrid& grid,
                                          const VariogramModel& model,
                                          AutoFitObjective objective, double max_distance,
                                          VariogramEstimator estimator) {
    if (!std::isfinite(max_distance)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: max_distance must be finite");
    }
    const auto cells = select_cells(grid, max_distance, estimator);
    if (cells.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: no usable experimental cells");
    }
    const auto layout = build_layout(model, false);
    std::vector<double> values(layout.size());
    for (std::size_t i = 0; i < layout.size(); ++i) values[i] = slot_value(model, layout[i]);
    int evals = 0;
    Objective obj{&cells, objective, estimator, model, &layout, &evals, nullptr};
    bool cancelled = false;
    const double phi = obj(values, &cancelled);
    return phi;
}

// --- model_from_parameters ---------------------------------------------------------
Result<VariogramModel> model_from_parameters(const VariogramModel& base,
                                             std::span<const AutoFitParameter> parameters) {
    const bool with_nugget_err =
        parameters.size() == build_layout(base, true).size();
    const auto layout = build_layout(base, with_nugget_err);
    if (parameters.size() != layout.size()) {
        return gs::core::make_error(
            ErrorCode::InvalidArgument, "autofit: parameter count does not match model layout",
            "expected " + std::to_string(layout.size()) + ", got " +
                std::to_string(parameters.size()));
    }
    std::vector<double> values(layout.size());
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const double v = parameters[i].value;
        auto r = check_domain(layout[i], v);
        if (!r) {
            return gs::core::make_error(r.error().code,
                                             r.error().message + " (" + parameters[i].name + ")");
        }
        values[i] = v;
    }
    VariogramModel m = build_model(base, layout, values);
    auto vr = m.validate();
    if (!vr) {
        return gs::core::make_error(vr.error().code, vr.error().message, vr.error().detail);
    }
    return m;
}

// --- autofit_variogram_ex ------------------------------------------------------------
Result<AutoFitResult> autofit_variogram_ex(const PolarVariogramGrid& grid,
                                           const AutoFitConfig& config,
                                           gs::core::JobContext& ctx) {
    if (!std::isfinite(config.max_distance)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: max_distance must be finite");
    }
    if (!std::isfinite(config.target_precision) || config.target_precision <= 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: target_precision must be > 0");
    }
    if (config.max_iterations < 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: max_iterations must be >= 0");
    }
    if (config.brent_max_iterations < 1) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: brent_max_iterations must be >= 1");
    }
    if (!std::isfinite(config.brent_tolerance) || config.brent_tolerance <= 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: brent_tolerance must be > 0");
    }

    const bool include_nugget_error =
        config.optimize_nugget_error ||
        (!config.parameters.empty() &&
         config.parameters.size() == build_layout(config.initial_model, true).size());
    const auto layout = build_layout(config.initial_model, include_nugget_error);

    if (config.parameters.size() != 0 && config.parameters.size() != layout.size()) {
        return gs::core::make_error(
            ErrorCode::InvalidArgument, "autofit: parameter count does not match model layout",
            "expected " + std::to_string(layout.size()) + ", got " +
                std::to_string(config.parameters.size()));
    }

    if (ctx.is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "autofit: cancelled before start");
    }

    const auto cells = select_cells(grid, config.max_distance, config.estimator);
    if (cells.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                         "autofit: no usable experimental cells");
    }

    std::vector<AutoFitParameter> params =
        config.parameters.empty()
            ? default_autofit_parameters(grid, config.initial_model, config.max_distance,
                                         config.estimator, include_nugget_error)
            : config.parameters;
    auto nr = normalize_parameters(config.initial_model, params, include_nugget_error);
    if (!nr) {
        return gs::core::make_error(nr.error().code, nr.error().message, nr.error().detail);
    }

    const std::size_t n = layout.size();
    std::vector<double> x(n), lo(n), hi(n);
    std::vector<std::size_t> free_idx;
    for (std::size_t i = 0; i < n; ++i) {
        lo[i] = params[i].min;
        hi[i] = params[i].max;
        x[i] = std::clamp(params[i].value, lo[i], hi[i]);
        if (!params[i].is_frozen() && hi[i] > lo[i]) free_idx.push_back(i);
    }

    int evaluations = 0;
    bool cancelled = false;
    Objective objective{&cells, config.objective, config.estimator, config.initial_model,
                        &layout, &evaluations, &ctx};

    auto check_cancel = [&]() -> bool {
        cancelled = cancelled || ctx.is_cancelled();
        return cancelled;
    };

    // Evaluate initial point.
    const double initial_obj = objective(x, &cancelled);
    if (check_cancel()) {
        return gs::core::make_error(ErrorCode::Cancelled, "autofit: cancelled");
    }

    double f = initial_obj;
    int iterations = 0;
    bool converged = false;
    double rel_change = 0.0;

    if (free_idx.empty()) {
        converged = true;
    } else {
        // Work in normalized free-parameter space s in [0, 1]^m so parameters
        // with very different physical scales (e.g. angle 0..180, range
        // 0..280, power 0..2, ratio 1..10) are balanced inside Powell's
        // conjugate direction set.
        const std::size_t m = free_idx.size();
        std::vector<double> span(m);
        std::vector<double> s(m);
        std::vector<double> x_eval = x;
        for (std::size_t k = 0; k < m; ++k) {
            const std::size_t idx = free_idx[k];
            span[k] = hi[idx] - lo[idx];
            s[k] = std::clamp((x[idx] - lo[idx]) / span[k], 0.0, 1.0);
        }

        auto eval_norm = [&](const std::vector<double>& sn) -> double {
            for (std::size_t k = 0; k < m; ++k) {
                const std::size_t idx = free_idx[k];
                x_eval[idx] = std::clamp(lo[idx] + sn[k] * span[k], lo[idx], hi[idx]);
            }
            return objective(x_eval, &cancelled);
        };

        auto sync_x = [&](const std::vector<double>& sn) {
            for (std::size_t k = 0; k < m; ++k) {
                const std::size_t idx = free_idx[k];
                x[idx] = std::clamp(lo[idx] + sn[k] * span[k], lo[idx], hi[idx]);
            }
        };

        // Feasible interval [tmin, tmax] for s + t * dir inside [0, 1]^m.
        auto feasible_range = [&](const std::vector<double>& base,
                                  const std::vector<double>& dir,
                                  double& tmin_out, double& tmax_out) {
            double tmin = -std::numeric_limits<double>::infinity();
            double tmax = std::numeric_limits<double>::infinity();
            for (std::size_t j = 0; j < m; ++j) {
                const double dj = dir[j];
                if (dj > 0.0) {
                    tmin = std::max(tmin, (0.0 - base[j]) / dj);
                    tmax = std::min(tmax, (1.0 - base[j]) / dj);
                } else if (dj < 0.0) {
                    tmin = std::max(tmin, (1.0 - base[j]) / dj);
                    tmax = std::min(tmax, (0.0 - base[j]) / dj);
                }
            }
            if (!std::isfinite(tmin)) tmin = 0.0;
            if (!std::isfinite(tmax)) tmax = 0.0;
            if (tmin > 0.0) tmin = 0.0;
            if (tmax < 0.0) tmax = 0.0;
            tmin_out = tmin;
            tmax_out = tmax;
        };

        // Direction set: initially the normalized coordinate axes.
        std::vector<std::vector<double>> dirs(m, std::vector<double>(m, 0.0));
        auto reset_dirs = [&]() {
            for (std::size_t k = 0; k < m; ++k) {
                std::fill(dirs[k].begin(), dirs[k].end(), 0.0);
                dirs[k][k] = 1.0;
            }
        };
        reset_dirs();
        bool dirs_are_axes = true;
        bool verified_on_axes = false;

        std::vector<double> st(m);
        std::vector<double> s_start(m);
        std::vector<double> xi(m);
        std::vector<double> s_ext(m);

        for (int iter = 0; iter < config.max_iterations; ++iter) {
            if (check_cancel()) {
                return gs::core::make_error(ErrorCode::Cancelled, "autofit: cancelled");
            }
            s_start = s;
            const double f0 = f;
            double del = 0.0;
            std::size_t ibig = 0;

            // --- Sweep through the current direction set ---------------------
            for (std::size_t k = 0; k < m; ++k) {
                const auto& u = dirs[k];
                double tmin = 0.0;
                double tmax = 0.0;
                feasible_range(s, u, tmin, tmax);
                if (tmax - tmin <= 1e-14) continue;

                // Use a uniform coarse bracket scan on the first iteration (or
                // for wide anisotropy-angle sweeps early on) so Brent enters
                // the global basin instead of stalling on a barrier/plateau.
                int scan_pts = 0;
                if (iter == 0 && dirs_are_axes) {
                    const ParamSlot::Kind kind = layout[free_idx[k]].kind;
                    if (kind == ParamSlot::Kind::Angle && span[k] >= 60.0) {
                        scan_pts = 25;
                    } else {
                        scan_pts = 9;
                    }
                } else if (iter == 1 && dirs_are_axes) {
                    const ParamSlot::Kind kind = layout[free_idx[k]].kind;
                    if (kind == ParamSlot::Kind::Angle && span[k] >= 60.0) {
                        scan_pts = 19;
                    }
                }

                auto h = [&](double t) -> double {
                    for (std::size_t j = 0; j < m; ++j) {
                        st[j] = std::clamp(s[j] + t * u[j], 0.0, 1.0);
                    }
                    return eval_norm(st);
                };

                double f1d = 0.0;
                const double t = brent_bounded(h, tmin, tmax, 0.0, f,
                                               config.brent_tolerance,
                                               config.brent_max_iterations,
                                               scan_pts, &ctx, &cancelled, &f1d);
                if (check_cancel()) {
                    return gs::core::make_error(ErrorCode::Cancelled,
                                                     "autofit: cancelled during line search");
                }
                if (f1d < f) {
                    const double dec = f - f1d;
                    if (dec > del) {
                        del = dec;
                        ibig = k;
                    }
                    for (std::size_t j = 0; j < m; ++j) {
                        s[j] = std::clamp(s[j] + t * u[j], 0.0, 1.0);
                    }
                    f = f1d;
                }
            }

            // --- Powell extrapolated test & direction replacement (Press §10.5) ---
            double xi_norm_sq = 0.0;
            for (std::size_t j = 0; j < m; ++j) {
                xi[j] = s[j] - s_start[j];
                xi_norm_sq += xi[j] * xi[j];
            }
            const double xi_norm = std::sqrt(xi_norm_sq);

            if (xi_norm > 1e-14) {
                double tmin_ext = 0.0;
                double tmax_ext = 0.0;
                feasible_range(s_start, xi, tmin_ext, tmax_ext);
                const double t_ext = std::min(2.0, tmax_ext);
                double fE = f;
                bool evaluated_ext = false;
                if (t_ext > 1.0 + 1e-9) {
                    for (std::size_t j = 0; j < m; ++j) {
                        s_ext[j] = std::clamp(s_start[j] + t_ext * xi[j], 0.0, 1.0);
                    }
                    fE = eval_norm(s_ext);
                    if (check_cancel()) {
                        return gs::core::make_error(ErrorCode::Cancelled,
                                                         "autofit: cancelled during net-step search");
                    }
                    evaluated_ext = true;
                }

                // Always search along the net step if it improves or passes
                // Powell's replacement criterion.
                const double fN = f;
                bool replace_dir = false;
                if (evaluated_ext && fE < f0) {
                    const double df = f0 - fN - del;
                    const double lhs = 2.0 * (f0 - 2.0 * fN + fE) * df * df;
                    const double rhs = del * (f0 - fE) * (f0 - fE);
                    replace_dir = (lhs < rhs);
                }

                if (replace_dir || (evaluated_ext && fE < fN)) {
                    double tmin_xi = 0.0;
                    double tmax_xi = 0.0;
                    feasible_range(s, xi, tmin_xi, tmax_xi);
                    if (tmax_xi - tmin_xi > 1e-14) {
                        auto h = [&](double t) -> double {
                            for (std::size_t j = 0; j < m; ++j) {
                                st[j] = std::clamp(s[j] + t * xi[j], 0.0, 1.0);
                            }
                            return eval_norm(st);
                        };
                        double f1d = 0.0;
                        const double t = brent_bounded(h, tmin_xi, tmax_xi, 0.0, f,
                                                       config.brent_tolerance,
                                                       config.brent_max_iterations,
                                                       0, &ctx, &cancelled, &f1d);
                        if (check_cancel()) {
                            return gs::core::make_error(
                                ErrorCode::Cancelled, "autofit: cancelled during net-step search");
                        }
                        if (f1d < f) {
                            for (std::size_t j = 0; j < m; ++j) {
                                s[j] = std::clamp(s[j] + t * xi[j], 0.0, 1.0);
                            }
                            f = f1d;
                        }
                    }
                    if (evaluated_ext && fE < f) {
                        s = s_ext;
                        f = fE;
                    }
                }

                if (replace_dir && m > 1 && xi_norm > 1e-12) {
                    for (std::size_t j = 0; j < m; ++j) xi[j] /= xi_norm;
                    dirs[ibig] = dirs[m - 1];
                    dirs[m - 1] = xi;
                    dirs_are_axes = false;
                    verified_on_axes = false;
                }
            }

            // Recompute real-space x after this iteration.
            sync_x(s);

            ++iterations;
            const double denom = std::max(std::abs(f), 1e-300);
            rel_change = std::abs(f0 - f) / denom;
            if (f0 == f) rel_change = 0.0;

            ctx.report_progress(static_cast<double>(iter + 1) /
                                    static_cast<double>(std::max(1, config.max_iterations)),
                                "autofit");

            if (rel_change < config.target_precision) {
                if (dirs_are_axes || verified_on_axes) {
                    converged = true;
                    break;
                }
                // Verify convergence on fresh coordinate axes to guard against
                // box-face degeneracy in the conjugate direction set.
                reset_dirs();
                dirs_are_axes = true;
                verified_on_axes = true;
            }
        }
    }

    // Final model.
    for (std::size_t i = 0; i < n; ++i) {
        params[i].value = std::clamp(x[i], lo[i], hi[i]);
    }
    VariogramModel fitted = build_model(config.initial_model, layout, x);
    auto vr = fitted.validate();
    if (!vr) {
        return gs::core::make_error(vr.error().code, vr.error().message, vr.error().detail);
    }

    AutoFitResult res;
    res.model = std::move(fitted);
    res.parameters = std::move(params);
    res.objective = f;
    res.initial_objective = initial_obj;
    res.relative_change = rel_change;
    res.iterations = iterations;
    res.evaluations = evaluations;
    res.cells_used = static_cast<int>(cells.size());
    res.converged = converged;
    return res;
}

Result<AutoFitResult> autofit_variogram_ex(const PolarVariogramGrid& grid,
                                           const AutoFitConfig& config) {
    gs::core::JobContext ctx;
    return autofit_variogram_ex(grid, config, ctx);
}

Result<VariogramModel> autofit_variogram(const PolarVariogramGrid& grid,
                                         const AutoFitConfig& config, gs::core::JobContext& ctx) {
    auto r = autofit_variogram_ex(grid, config, ctx);
    if (!r) return gs::core::make_error(r.error().code, r.error().message, r.error().detail);
    return r->model;
}

Result<VariogramModel> autofit_variogram(const PolarVariogramGrid& grid,
                                         const AutoFitConfig& config) {
    gs::core::JobContext ctx;
    return autofit_variogram(grid, config, ctx);
}

}  // namespace gs::gridding
