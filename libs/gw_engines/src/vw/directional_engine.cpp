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

// Leftovers round, item 3: the traditional cross semivariogram of gamv
// (ivtype 2), written from gamv.f's pair loop with the same geometry as
// computeExperimentalVariogramGslib (single-precision direction cosines, lag
// tolerance, azimuth/dip tolerance, bandwidths):
//   γ_th(h) = Σ w_i w_j (t_j - t_i)(h_j - h_i) / (2 Σ w_i w_j)
// over the pairs with both variables valid at both ends; each pair counts once
// (also omnidirectional). As in gamv, tail_mean is the mean of the head
// variable and head_mean that of the tail variable over both ends of the pairs.
Result<std::vector<DirectionalCurve>> cross_curves(const Dataset& ds, const VariablePair& vp,
                                                   const std::vector<Direction3>& dirs, const ExpVarParams& p,
                                                   JobContext& ctx) {
    const auto role_column = [&](ColumnRole role) -> const Column* {
        const auto it = ds.roles.find(role);
        if (it == ds.roles.end() || it->second.empty()) return nullptr;
        const std::size_t idx = it->second.front();
        return idx < ds.columns.size() ? &ds.columns[idx] : nullptr;
    };
    const Column* cx = role_column(ColumnRole::X);
    const Column* cy = role_column(ColumnRole::Y);
    const Column* cz = ds.is3d() ? role_column(ColumnRole::Z) : nullptr;
    if (!cx || !cy) return bad_input("vw.directional: dataset has no X and Y column roles");
    const Column* ch = ds.column(vp.head);
    const Column* ct = ds.column(vp.tail);
    if (!ch || !ct)
        return make_gw_error(ErrorCode::InvalidArgument, kUnknownColumn,
                             "vw.directional: no column '" + (ch ? vp.tail : vp.head) + "'");
    const WeightSet* ws = nullptr;
    if (p.weight_set) {
        ws = ds.weight_set(*p.weight_set);
        if (!ws) return bad_input("vw.directional: no weight set '" + *p.weight_set + "'");
    }
    struct Pt {
        double x, y, z, h, t, w;
    };
    std::vector<Pt> pts;
    const std::size_t n = ds.row_count();
    auto ok = [&](double v) { return std::isfinite(v) && v >= p.tmin && v < p.tmax; };
    for (std::size_t r = 0; r < n; ++r) {
        const double x = cx->values[r], y = cy->values[r], z = cz ? cz->values[r] : 0.0;
        const double h = ch->values[r], t = ct->values[r], w = ws ? ws->w[r] : 1.0;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !ok(h) || !ok(t)) continue;
        if (!std::isfinite(w) || w <= 0.0) continue;
        pts.push_back({x, y, z, h, t, w});
    }
    constexpr double kEps = 1.0e-20;   // gamv EPSLON
    const int nl = p.nlags + 1;
    const double xlag = p.lag_spacing;
    const double xltol = p.lag_tol > 0.0 ? p.lag_tol : 0.5 * xlag;
    const double maxH = (static_cast<double>(nl) - 0.5) * xlag;
    const auto rad = [](double deg) { return static_cast<float>(deg) * 3.14159265F / 180.0F; };
    struct Geom {
        double ux, uy, csatol, uz, uh, csdtol, bandh, bandv;
        bool test_az, test_dip;
    };
    std::vector<Geom> geom;
    for (const auto& d : dirs) {
        Geom g{};
        const float az = rad(azimuth_to_math_deg(d.azimuth));   // as vw.directional
        g.ux = std::cos(az);
        g.uy = std::sin(az);
        const double atol = d.az_tol <= 0.0 ? 45.0 : d.az_tol;
        g.csatol = std::cos(rad(atol));
        g.test_az = atol < 90.0;
        const float declin = rad(90.0 - d.dip);
        g.uz = std::cos(declin);
        g.uh = std::sin(declin);
        const double dtol = d.dip_tol <= 0.0 ? 45.0 : d.dip_tol;
        g.csdtol = std::cos(rad(dtol));
        g.test_dip = dtol < 90.0;
        g.bandh = d.bandh;
        g.bandv = d.bandv;
        geom.push_back(g);
    }
    struct Acc {
        std::int64_t count = 0;
        double sum_h = 0, sw = 0, sg = 0, st = 0, sh = 0;
    };
    std::vector<Acc> acc(geom.size() * static_cast<std::size_t>(nl));
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if ((i & 63) == 0) {
            if (ctx.is_cancelled()) return cancelled_error("vw.directional");
            ctx.report_progress(static_cast<double>(i) / static_cast<double>(pts.size()), "vw.directional");
        }
        const Pt& a = pts[i];
        for (std::size_t j = i + 1; j < pts.size(); ++j) {
            const Pt& b = pts[j];
            const double dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
            const double hs = dx * dx + dy * dy + dz * dz;
            if (hs > maxH * maxH) continue;
            const double h = std::sqrt(std::max(hs, 0.0));
            if (h <= kEps) continue;
            int lagbeg = -1, lagend = -1;
            for (int k = 0; k < nl; ++k) {
                const double nominal = xlag * static_cast<double>(k);
                if (h >= nominal - xltol && h <= nominal + xltol) {
                    if (lagbeg < 0) lagbeg = k;
                    lagend = k;
                }
            }
            if (lagend < 0) continue;
            const double dxy_abs = std::sqrt(std::max(dx * dx + dy * dy, 0.0));
            const double pw = a.w * b.w;
            const double g2 = (b.t - a.t) * (b.h - a.h);
            for (std::size_t id = 0; id < geom.size(); ++id) {
                const Geom& g = geom[id];
                double dxy = dxy_abs;
                const double dcazm = dxy < kEps ? 1.0 : (dx * g.ux + dy * g.uy) / dxy;
                if (g.test_az && std::abs(dcazm) < g.csatol) continue;
                if (std::abs(g.ux * dy - g.uy * dx) > g.bandh) continue;
                if (dcazm < 0.0) dxy = -dxy;
                const double dcdec = (dxy * g.uh + dz * g.uz) / h;
                if (g.test_dip && std::abs(dcdec) < g.csdtol) continue;
                if (std::abs(g.uh * dz - g.uz * dxy) > g.bandv) continue;
                for (int k = lagbeg; k <= lagend; ++k) {
                    Acc& c = acc[id * static_cast<std::size_t>(nl) + static_cast<std::size_t>(k)];
                    c.count += 1;
                    c.sum_h += h;
                    c.sw += pw;
                    c.sg += pw * g2;
                    c.st += pw * 0.5 * (a.h + b.h);
                    c.sh += pw * 0.5 * (a.t + b.t);
                }
            }
        }
    }
    std::vector<DirectionalCurve> out;
    for (std::size_t id = 0; id < geom.size(); ++id) {
        DirectionalCurve curve;
        curve.dir = dirs[id];
        curve.est = Estimator::CrossSemivariogram;
        curve.head = vp.head;
        curve.tail = vp.tail;
        for (int k = 0; k < nl; ++k) {
            const Acc& c = acc[id * static_cast<std::size_t>(nl) + static_cast<std::size_t>(k)];
            LagBin lb;
            lb.lag_center = static_cast<double>(k) * xlag;
            lb.pairs = c.count;
            lb.weight_sum = c.sw;
            lb.mean_distance = c.count > 0 ? c.sum_h / static_cast<double>(c.count) : 0.0;
            lb.value = c.sw > 0.0 ? c.sg / (2.0 * c.sw) : 0.0;
            lb.tail_mean = c.sw > 0.0 ? c.st / c.sw : 0.0;
            lb.head_mean = c.sw > 0.0 ? c.sh / c.sw : 0.0;
            lb.head_var = lb.tail_var = std::numeric_limits<double>::quiet_NaN();
            curve.lags.push_back(lb);
        }
        out.push_back(std::move(curve));
    }
    return out;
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
            // Leftovers item 3: the traditional cross semivariogram (gamv ivtype 2).
            if (vp.head != vp.tail || vp.est == Estimator::CrossSemivariogram) {
                if (vp.est != Estimator::CrossSemivariogram)
                    return not_implemented("cross variograms other than the cross semivariogram in vw.directional");
                continue;
            }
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
            if (vp.est == Estimator::CrossSemivariogram) {
                auto cc = cross_curves(ds, vp, dirs, p, ctx);
                if (!cc) return cc.error();
                for (auto& c : *cc) out.curves.push_back(std::move(c));
                continue;
            }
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
