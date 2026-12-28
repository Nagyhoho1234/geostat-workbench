// gw_engines/src/vw/directional_engine.cpp — vw.directional: VarioWin's
// directional engine behind IExperimentalEngine, with GSLIB gamv semantics
// (vw::variogram::computeExperimentalVariogramGslib).
#include "vw_adapters.hpp"

#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include "vw/variogram/experimental_variogram.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <utility>

namespace gw::engines::vw_adapters {
namespace {

bool supported(Estimator est) noexcept {
    switch (est) {
        case Estimator::Semivariogram:
        case Estimator::Covariance:
        case Estimator::Correlogram:
        case Estimator::Madogram:
        case Estimator::Indicator:
        case Estimator::StandardizedSemivariogram:
            return true;
        default:
            return false;
    }
}

double lag_value(const ::vw::VariogramLagBin& b, Estimator est) noexcept {
    switch (est) {
        case Estimator::Covariance: return b.covarianceValue;
        case Estimator::Correlogram: return b.correlogramValue;
        case Estimator::Madogram: return b.madogramValue;
        case Estimator::StandardizedSemivariogram: return b.stdVariogramValue;
        default: return b.variogramValue;   // Semivariogram, Indicator
    }
}

class DirectionalEngine final : public IExperimentalEngine {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kDirectional; }

    [[nodiscard]] Result<ExperimentalVariogram> compute(const Dataset& ds, const ExpVarParams& p,
                                                        JobContext& ctx) override {
        if (p.variables.empty()) return bad_input("vw.directional: no variable pair requested");
        if (!(p.lag_spacing > 0.0) || !std::isfinite(p.lag_spacing))
            return bad_input("vw.directional: lag_spacing must be > 0");
        if (p.nlags < 1) return bad_input("vw.directional: nlags must be >= 1");
        for (const auto& vp : p.variables) {
            if (vp.head != vp.tail) return not_implemented("cross variograms in vw.directional");
            if (!supported(vp.est)) return not_implemented("this estimator in vw.directional");
        }

        std::vector<Direction3> dirs = p.directions;
        if (dirs.empty()) dirs.push_back(Direction3{});   // omnidirectional

        ::vw::variogram::ComputeParams cp;
        cp.lagSpacing = p.lag_spacing;
        cp.lagTolerance = p.lag_tol > 0.0 ? p.lag_tol : 0.5 * p.lag_spacing;
        cp.numLags = p.nlags + 1;   // gamv lags 2..nlag+2: distances 0, xlag, ..., nlag*xlag
        for (const auto& d : dirs) {
            ::vw::variogram::DirectionalParams dp;
            dp.directionDeg = azimuth_to_math_deg(d.azimuth);
            dp.angleToleranceDeg = d.az_tol;
            dp.dipDeg = d.dip;
            dp.dipToleranceDeg = d.dip_tol;
            dp.bandwidthH = d.bandh;
            dp.bandwidthV = d.bandv;
            cp.directions.push_back(dp);
        }
        cp.isCancelled = [&ctx] { return ctx.is_cancelled(); };

        ExperimentalVariogram out;
        out.engine = ExperimentalVariogram::Engine::Directional;
        out.bin_layout = BinLayout::CentredOnMultiples;   // bin k centred on k * lag_spacing, k = 0 .. nlags
        out.lag_spacing = p.lag_spacing;
        out.lag_tol = cp.lagTolerance;
        out.nlags = p.nlags;
        // GSLIB isill: (indicator) semivariograms are divided by the data variance below.
        out.standardized = p.standardize_sill && std::any_of(p.variables.begin(), p.variables.end(), [](const auto& v) {
                               return v.est == Estimator::Semivariogram || v.est == Estimator::Indicator;
                           });

        const double nvar = static_cast<double>(p.variables.size());
        for (std::size_t iv = 0; iv < p.variables.size(); ++iv) {
            const VariablePair& vp = p.variables[iv];
            if (ctx.is_cancelled()) return cancelled_error("vw.directional");
            PointRequest req;
            req.variable = vp.head;
            req.weight_set = p.weight_set;
            req.tmin = p.tmin;
            req.tmax = p.tmax;
            if (vp.est == Estimator::Indicator) {
                // cdf convention of ik3d/sisim (D-05): v <= cut -> 1, else 0 (gw::indicator_code)
                const double cut = vp.cutoff;
                req.value_transform = [cut](double v) { return indicator_code(v, cut); };
            }
            auto pts = extract_points(ds, req);
            if (!pts) return pts.error();

            cp.progress = [&ctx, iv, nvar](double f) {
                ctx.report_progress((static_cast<double>(iv) + f) / nvar, "vw.directional");
            };
            ::vw::ExperimentalVariogram ev;
            try {
                ev = ::vw::variogram::computeExperimentalVariogramGslib(pts->data, 0, cp);
            } catch (const ::vw::variogram::ComputationCancelled&) {
                return cancelled_error("vw.directional");
            } catch (const std::exception& e) {
                return bad_input(std::string("vw.directional: ") + e.what());
            }

            // GSLIB isill: divide (indicator) semivariograms by the variance of the data.
            double sill = std::numeric_limits<double>::quiet_NaN();
            if (p.standardize_sill &&
                (vp.est == Estimator::Semivariogram || vp.est == Estimator::Indicator)) {
                const auto& pv = pts->data.points();
                if (!pv.empty()) {
                    double s = 0.0, ss = 0.0;
                    for (const auto& q : pv) {
                        s += q.values[0];
                        ss += q.values[0] * q.values[0];
                    }
                    const double m = s / static_cast<double>(pv.size());
                    sill = ss / static_cast<double>(pv.size()) - m * m;
                }
            }

            for (std::size_t id = 0; id < dirs.size(); ++id) {
                DirectionalCurve curve;
                curve.dir = dirs[id];
                curve.est = vp.est;
                curve.head = vp.head;
                curve.tail = vp.tail;
                curve.cutoff = vp.est == Estimator::Indicator ? vp.cutoff : 0.0;
                const auto& vlags = ev.directions()[id].lags;
                for (std::size_t k = 0; k < vlags.size(); ++k) {
                    const auto& b = vlags[k];
                    LagBin lb;
                    lb.lag_center = static_cast<double>(k) * p.lag_spacing;
                    lb.mean_distance = b.meanDistance;
                    lb.pairs = static_cast<std::int64_t>(b.pairCount);
                    lb.weight_sum = b.pairWeightSum;
                    lb.value = lag_value(b, vp.est);
                    if (sill > 0.0) lb.value /= sill;
                    lb.head_mean = b.meanHead;
                    lb.tail_mean = b.meanTail;
                    lb.head_var = b.varHead;
                    lb.tail_var = b.varTail;
                    curve.lags.push_back(lb);
                }
                out.curves.push_back(std::move(curve));
            }
        }
        ctx.report_progress(1.0, "vw.directional");
        return out;
    }
};

}  // namespace

std::unique_ptr<IExperimentalEngine> make_directional_engine() {
    return std::make_unique<DirectionalEngine>();
}

}  // namespace gw::engines::vw_adapters

#else

namespace gw::engines::vw_adapters {
std::unique_ptr<IExperimentalEngine> make_directional_engine() { return nullptr; }
}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
