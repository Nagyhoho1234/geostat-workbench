// gs.powell — default IVariogramFitter (WS7a, decision D8).
//
// A weighted least-squares fit of the unified model to the lags of the chosen
// curves, minimised with the bounded Powell method Gridding Studio uses for
// its AutoFit (powell.hpp explains why it is a re-implementation). Works on
// any engine's ExperimentalVariogram:
//   * horizontal curves (dip = 0, or omnidirectional): the model is evaluated
//     through the exact unified -> GS 2D conversion with gs_gridding's own
//     component formulas, so the fitted model kriges identically in GS;
//   * curves with a dip: gw::VariogramModel::gamma (3D, WS5).
// Parameters: nugget_micro (unless fix_nugget; nugget_error is held), per
// structure sill, length (not for Power/Linear, whose length is a pure
// scale), power exponent (Power), anis1 (horizontal curves in >= 2 azimuths,
// unless fix_anisotropy_ratios; also in a 3D fit, from its horizontal curves),
// anis2 (dipping curves), azimuth (same condition as anis1, unless
// fix_angles). With fewer than two horizontal azimuths anis1 and the azimuth
// keep their start values (a note says so in a 3D fit). Structure types never
// change.
#if defined(GW_HAVE_GS_GRIDDING)

#include "gs_adapters.hpp"
#include "gs_bridge.hpp"
#include "powell.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace gw::engines::gsadapt {

namespace {

constexpr double kHuge = 1e30;

struct LagPoint {
    double dx, dy, dz;   // separation vector of the lag (mean distance along the curve direction)
    double gamma_hat;
    double pairs;
    double dist;
};

enum class Slot : std::uint8_t { NuggetMicro, Sill, Length, Power, Anis1, Anis2, Azimuth };
struct Param {
    Slot slot;
    std::size_t s;   // structure index
};

bool semivariogram_like(Estimator e) noexcept {
    return e == Estimator::Semivariogram || e == Estimator::CrossSemivariogram ||
           e == Estimator::StandardizedSemivariogram || e == Estimator::Indicator;
}

double get(const VariogramModel& m, const Param& p) {
    switch (p.slot) {
        case Slot::NuggetMicro: return m.nugget_micro;
        case Slot::Sill: return m.structures[p.s].sill;
        case Slot::Length: return m.structures[p.s].length;
        case Slot::Power: return m.structures[p.s].power;
        case Slot::Anis1: return m.structures[p.s].aniso.anis1;
        case Slot::Anis2: return m.structures[p.s].aniso.anis2;
        case Slot::Azimuth: return m.structures[p.s].aniso.azimuth;
    }
    return 0.0;
}

void set(VariogramModel& m, const Param& p, double v) {
    switch (p.slot) {
        case Slot::NuggetMicro: m.nugget_micro = v; break;
        case Slot::Sill: m.structures[p.s].sill = v; break;
        case Slot::Length: m.structures[p.s].length = v; break;
        case Slot::Power: m.structures[p.s].power = v; break;
        case Slot::Anis1: m.structures[p.s].aniso.anis1 = v; break;
        case Slot::Anis2: m.structures[p.s].aniso.anis2 = v; break;
        case Slot::Azimuth: m.structures[p.s].aniso.azimuth = v; break;
    }
}

class PowellFitter final : public IVariogramFitter {
public:
    std::string_view id() const override { return ids::kPowell; }

    Result<FitResult> fit(const ExperimentalVariogram& ev, const VariogramModel& start, const FitSpec& spec,
                          JobContext& ctx) override {
        if (start.structures.empty() && spec.fix_nugget)
            return make_gw_error(ErrorCode::InvalidArgument, kNoCurves, "nothing to fit");
        // ---- lags --------------------------------------------------------------------
        std::vector<std::size_t> idx = spec.curves;
        if (idx.empty())
            for (std::size_t i = 0; i < ev.curves.size(); ++i) idx.push_back(i);
        std::vector<LagPoint> lags;
        bool horizontal = true;
        bool omni = false;
        std::set<double> azimuths;
        std::set<double> flat_azimuths;   // azimuths of horizontal directional curves (N-8)
        for (const std::size_t ci : idx) {
            if (ci >= ev.curves.size())
                return make_gw_error(ErrorCode::InvalidArgument, kNoCurves, "curve index out of range");
            const DirectionalCurve& c = ev.curves[ci];
            if (!semivariogram_like(c.est)) return not_implemented("Powell fit of covariance/correlogram curves");
            const bool c_omni_h = c.dir.az_tol >= 90.0;
            const bool c_flat = c.dir.dip == 0.0 || c.dir.dip_tol >= 90.0;
            horizontal = horizontal && c_flat;
            omni = omni || c_omni_h;
            if (!c_omni_h) azimuths.insert(std::fmod(std::fmod(c.dir.azimuth, 180.0) + 180.0, 180.0));
            if (!c_omni_h && c_flat) flat_azimuths.insert(std::fmod(std::fmod(c.dir.azimuth, 180.0) + 180.0, 180.0));
            const double az = c.dir.azimuth * std::numbers::pi / 180.0;
            const double dip = c_flat ? 0.0 : c.dir.dip * std::numbers::pi / 180.0;
            for (const LagBin& b : c.lags) {
                if (b.pairs <= 0 || !(b.mean_distance > 0.0) || !std::isfinite(b.value)) continue;
                if (spec.max_lag > 0.0 && b.mean_distance > spec.max_lag) continue;
                const double r = b.mean_distance;
                lags.push_back({r * std::sin(az) * std::cos(dip), r * std::cos(az) * std::cos(dip), r * std::sin(dip),
                                b.value, static_cast<double>(b.pairs), r});
            }
        }
        if (lags.empty()) return make_gw_error(ErrorCode::InvalidArgument, kNoCurves, "no usable lags");
        double gmax = 0.0, dmax = 0.0;
        for (const auto& l : lags) {
            gmax = std::max(gmax, std::abs(l.gamma_hat));
            dmax = std::max(dmax, l.dist);
        }
        if (!(gmax > 0.0)) gmax = 1.0;

        // ---- parameters and bounds -----------------------------------------------------
        std::vector<Param> params;
        std::vector<double> lo, hi;
        auto add = [&](Slot sl, std::size_t s, double a, double b) {
            params.push_back({sl, s});
            const double v = get(start, params.back());
            lo.push_back(std::min(a, v));
            hi.push_back(std::max(b, v));
        };
        if (!spec.fix_nugget) add(Slot::NuggetMicro, 0, 0.0, 2.0 * gmax);
        // N-8: a 3D fit also fits anis1/azimuth from its horizontal curves (the 3D
        // evaluation uses the full VariogramModel::gamma, which honours both).
        const bool fit_anis1 = !spec.fix_anisotropy_ratios && flat_azimuths.size() >= 2;
        const bool fit_az = !spec.fix_angles && flat_azimuths.size() >= 2;
        for (std::size_t s = 0; s < start.structures.size(); ++s) {
            const StructureType t = start.structures[s].type;
            const bool bounded = is_bounded(t);
            // N-37: Linear/Power keep their length A as a pure scale, γ = C·(h/A)^p, so the
            // sill C needed to reach gmax at dmax grows like (A/dmax)^p (p <= 2).
            double sill_hi = (bounded ? 2.0 : 10.0) * gmax;
            if ((t == StructureType::Linear || t == StructureType::Power) && dmax > 0.0) {
                const double a = start.structures[s].length;
                const double ratio = std::isfinite(a) && a > dmax ? a / dmax : 1.0;
                sill_hi *= t == StructureType::Linear ? ratio : ratio * ratio;
            }
            add(Slot::Sill, s, 0.0, sill_hi);
            if (t != StructureType::Power && t != StructureType::Linear) add(Slot::Length, s, dmax * 1e-3, 3.0 * dmax);
            if (t == StructureType::Power) add(Slot::Power, s, 0.01, 1.99);
            if (fit_anis1) add(Slot::Anis1, s, 0.02, fit_az ? 1.0 : 50.0);
            if (!spec.fix_anisotropy_ratios && !horizontal) add(Slot::Anis2, s, 0.02, 50.0);
            if (fit_az) {
                const double a0 = start.structures[s].aniso.azimuth;
                add(Slot::Azimuth, s, a0 - 90.0, a0 + 90.0);
            }
        }

        // ---- model evaluation -------------------------------------------------------------
        VariogramModel scratch = start;
        FitResult out;
        if (horizontal) {
            auto g = to_gs_model(start);
            if (!g) return with_cancel_code(g.error());   // review L2
        } else if (!std::isfinite(start.gamma(lags.front().dx, lags.front().dy, lags.front().dz))) {
            return not_implemented("3D model evaluation for dipping curves (WS5 VariogramModel::gamma)");
        }
        auto objective = [&](const std::vector<double>& x) -> double {
            for (std::size_t i = 0; i < params.size(); ++i) set(scratch, params[i], x[i]);
            std::vector<double> pred(lags.size());
            if (horizontal) {
                auto g = to_gs_model(scratch);
                if (!g) return kHuge;
                for (std::size_t i = 0; i < lags.size(); ++i) pred[i] = g->evaluate(lags[i].dx, lags[i].dy);
            } else {
                for (std::size_t i = 0; i < lags.size(); ++i)
                    pred[i] = scratch.gamma(lags[i].dx, lags[i].dy, lags[i].dz);
            }
            double phi = 0.0;
            for (std::size_t i = 0; i < lags.size(); ++i) {
                const double r = lags[i].gamma_hat - pred[i];
                double w = 1.0;
                switch (spec.weighting) {
                    case FitSpec::Weighting::Equal: w = 1.0; break;
                    case FitSpec::Weighting::Pairs: w = lags[i].pairs; break;
                    case FitSpec::Weighting::PairsOverDistance: w = lags[i].pairs / lags[i].dist; break;
                    case FitSpec::Weighting::Cressie:
                        if (!(pred[i] > 1e-12)) return kHuge;
                        w = lags[i].pairs / (pred[i] * pred[i]);
                        break;
                }
                phi += w * r * r;
                if (!std::isfinite(phi)) return kHuge;
            }
            return phi;
        };

        std::vector<double> x0;
        for (const auto& p : params) x0.push_back(get(start, p));
        PowellOptions po;
        po.max_iterations = spec.max_iterations;
        po.tolerance = spec.tolerance;
        const PowellResult pr = powell_minimize(objective, x0, lo, hi, po, [&] { return ctx.is_cancelled(); });
        if (pr.cancelled) return cancelled_error("Powell fit");

        out.model = start;
        for (std::size_t i = 0; i < params.size(); ++i) set(out.model, params[i], pr.x[i]);
        for (auto& s : out.model.structures) {   // keep azimuths in [0, 360)
            s.aniso.azimuth = std::fmod(s.aniso.azimuth, 360.0);
            if (s.aniso.azimuth < 0.0) s.aniso.azimuth += 360.0;
        }
        out.objective = pr.f;
        out.iterations = pr.iterations;
        out.converged = pr.converged;
        out.notes.push_back("gs.powell: " + std::to_string(params.size()) + " parameters, " +
                            std::to_string(lags.size()) + " lags, " + std::to_string(pr.evaluations) +
                            " evaluations");
        if (omni && fit_anis1)
            out.notes.push_back("omnidirectional curves are evaluated along their nominal azimuth");
        if (!horizontal && !fit_anis1 && !spec.fix_anisotropy_ratios)
            out.notes.push_back("3D fit: anis1 and azimuth held at their start values (fewer than two horizontal "
                                "directions)");
        if (!spec.fix_nugget && start.nugget_error > 0.0)
            out.notes.push_back("nugget_error held at its start value; nugget_micro fitted");
        ctx.report_progress(1.0, "powell");
        return out;
    }
};

}  // namespace

std::unique_ptr<IService> make_powell_fitter() { return std::make_unique<PowellFitter>(); }

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
