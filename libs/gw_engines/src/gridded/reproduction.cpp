// Realization reproduction checks (link 2, WS12). See gw/engines/reproduction.hpp.
#include "gw/engines/reproduction.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>

namespace gw::engines::reproduction {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double lag_distance(const LagBin& b) noexcept {
    return b.pairs > 0 && std::isfinite(b.mean_distance) && b.mean_distance > 0 ? b.mean_distance : b.lag_center;
}

bool starts_at_zero(Estimator e) noexcept {
    return e == Estimator::Semivariogram || e == Estimator::StandardizedSemivariogram ||
           e == Estimator::Indicator || e == Estimator::Madogram;
}

// Value of a gridded curve at distance h (linear in distance; γ(0) = 0 for
// semivariogram-type estimators); NaN outside the computed lags.
double interpolate(const DirectionalCurve& c, double h) {
    std::vector<std::pair<double, double>> pts;
    if (starts_at_zero(c.est)) pts.emplace_back(0.0, 0.0);
    for (const auto& b : c.lags)
        if (b.pairs > 0 && std::isfinite(b.value)) pts.emplace_back(b.mean_distance, b.value);
    if (pts.empty()) return kNaN;
    const double tol = 1e-9 * std::max(1.0, std::abs(h));
    if (h < pts.front().first - tol || h > pts.back().first + tol) return kNaN;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const auto [x0, y0] = pts[i];
        const auto [x1, y1] = pts[i + 1];
        if (h <= x1 + tol) {
            if (x1 - x0 <= 0) return y1;
            const double t = std::clamp((h - x0) / (x1 - x0), 0.0, 1.0);
            return y0 + t * (y1 - y0);
        }
    }
    return pts.back().second;
}

// Omnidirectional realization curve at the data lags (N-9): each axis curve is
// interpolated at the data lag distance h and the axes are pooled with the pair
// count of their bin nearest to h. Pooling by step index mixed different
// distances whenever the grid steps differ (xsiz != zsiz).
DirectionalCurve pool_at(const std::vector<DirectionalCurve>& axes, const DirectionalCurve& data_curve,
                         const Direction3& dir) {
    DirectionalCurve out = axes.front();
    out.dir = dir;
    out.lags.clear();
    for (const auto& db : data_curve.lags) {
        const double h = lag_distance(db);
        LagBin acc;
        double sv = 0, sw = 0;
        for (const auto& c : axes) {
            const double y = interpolate(c, h);
            if (!std::isfinite(y)) continue;
            std::int64_t n = 0;
            double best = std::numeric_limits<double>::infinity();
            for (const auto& b : c.lags) {
                if (b.pairs <= 0 || !std::isfinite(b.value)) continue;
                const double d = std::abs(b.mean_distance - h);
                if (d < best) {
                    best = d;
                    n = b.pairs;
                }
            }
            const double w = static_cast<double>(std::max<std::int64_t>(n, 1));
            acc.pairs += std::max<std::int64_t>(n, 1);
            sv += w * y;
            sw += w;
        }
        acc.lag_center = acc.mean_distance = h;
        acc.weight_sum = sw;
        acc.value = sw > 0 ? sv / sw : kNaN;
        if (!(sw > 0)) acc.pairs = 0;
        acc.head_var = acc.tail_var = kNaN;
        out.lags.push_back(acc);
    }
    return out;
}

std::string direction_label(const Direction3& d) {
    std::ostringstream s;
    s.precision(4);
    s << "az " << d.azimuth << " dip " << d.dip;
    if (d.az_tol >= 90.0 && d.dip_tol >= 90.0) return "omnidirectional";
    return s.str();
}

}  // namespace

std::vector<double> default_quantile_levels() {
    std::vector<double> l = {0.01, 0.025, 0.05};
    for (int i = 1; i <= 19; ++i) l.push_back(0.05 * i);   // 0.05 … 0.95
    l.erase(std::unique(l.begin(), l.end(), [](double a, double b) { return std::abs(a - b) < 1e-12; }), l.end());
    l.push_back(0.975);
    l.push_back(0.99);
    return l;
}

std::vector<double> weighted_quantiles(std::span<const double> values, std::span<const double> weights,
                                       std::span<const double> levels) {
    std::vector<std::pair<double, double>> vw;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double w = weights.empty() ? 1.0 : (i < weights.size() ? weights[i] : 0.0);
        if (std::isfinite(values[i]) && std::isfinite(w) && w > 0) vw.emplace_back(values[i], w);
    }
    std::vector<double> out(levels.size(), kNaN);
    if (vw.empty()) return out;
    std::sort(vw.begin(), vw.end());
    double total = 0;
    for (const auto& p : vw) total += p.second;
    // Midpoint cdf: F_i = (Σ_{j<i} w_j + w_i / 2) / W.
    std::vector<double> F(vw.size());
    double acc = 0;
    for (std::size_t i = 0; i < vw.size(); ++i) {
        F[i] = (acc + 0.5 * vw[i].second) / total;
        acc += vw[i].second;
    }
    for (std::size_t k = 0; k < levels.size(); ++k) {
        const double p = levels[k];
        if (p <= F.front()) {
            out[k] = vw.front().first;
            continue;
        }
        if (p >= F.back()) {
            out[k] = vw.back().first;
            continue;
        }
        const auto it = std::upper_bound(F.begin(), F.end(), p);
        const std::size_t hi = static_cast<std::size_t>(it - F.begin());
        const std::size_t lo = hi - 1;
        const double t = (F[hi] - F[lo]) > 0 ? (p - F[lo]) / (F[hi] - F[lo]) : 0.0;
        out[k] = vw[lo].first + t * (vw[hi].first - vw[lo].first);
    }
    return out;
}

Result<ReproductionCheck> build_check(const CheckInputs& in, JobContext& ctx) {
    if (!in.stack) return make_gw_error(ErrorCode::InvalidArgument, kNoInput, "no realization stack");
    const GridDef& def = in.stack->def();
    std::vector<std::int64_t> reals = in.realizations;
    if (reals.empty())
        for (std::int64_t i = 0; i < in.stack->realizations(); ++i) reals.push_back(i);
    if (reals.empty()) return make_gw_error(ErrorCode::InvalidArgument, kNoInput, "the stack has no realizations");
    for (auto r : reals)
        if (r < 0 || r >= in.stack->realizations())
            return make_gw_error(ErrorCode::InvalidArgument, kNoInput,
                                 "realization " + std::to_string(r + 1) + " is not in the stack");

    ReproductionCheck chk;
    chk.realizations = reals;   // contracts-v4
    // ---- the curves to follow --------------------------------------------------------------
    gridded::GriddedParams gp = in.gridded;
    struct Plan {
        gridded::GridStep step;
        int nlags = 1;
        bool omni = false;   // pool the axis steps (omnidirectional data curve)
        double hmax = 0.0;   // largest data lag distance
    };
    std::vector<Plan> plans;
    if (in.data_variogram && !in.data_variogram->curves.empty()) {
        chk.data_variogram = *in.data_variogram;
        for (const auto& c : chk.data_variogram.curves) {
            Plan pl;
            pl.step = gridded::nearest_step(def, c.dir, 0.0);
            pl.omni = c.dir.az_tol >= 90.0 && c.dir.dip_tol >= 90.0;
            double hmax = 0;
            for (const auto& b : c.lags) hmax = std::max(hmax, lag_distance(b));
            pl.hmax = hmax;
            const double len = gridded::step_length(def, pl.step);
            pl.nlags = std::max(1, static_cast<int>(std::ceil(hmax / len - 1e-9)) + 1);
            plans.push_back(pl);
        }
    } else {
        // Template over the grid steps; envelopes at the gridded lags.
        std::vector<gridded::GridStep> steps = gp.steps.empty() ? gridded::axis_steps(def) : gp.steps;
        chk.data_variogram.engine = ExperimentalVariogram::Engine::Gridded;
        chk.data_variogram.bin_layout = BinLayout::GridSteps;
        chk.data_variogram.nlags = gp.nlags;
        chk.data_variogram.lag_spacing = gridded::step_length(def, steps.front());
        for (const auto& s : steps) {
            DirectionalCurve c;
            c.dir = gridded::step_direction(def, s);
            c.est = gp.est;
            c.head = c.tail = gp.variable;
            c.cutoff = gp.cutoff;
            const double len = gridded::step_length(def, s);
            for (int k = 1; k <= gp.nlags; ++k) {
                LagBin b;
                b.lag_center = b.mean_distance = len * k;
                b.value = kNaN;
                b.head_var = b.tail_var = kNaN;
                c.lags.push_back(b);
            }
            chk.data_variogram.curves.push_back(std::move(c));
            plans.push_back({s, gp.nlags, false});
        }
    }

    // ---- realizations --------------------------------------------------------------------------
    const std::size_t nc = chk.data_variogram.curves.size();
    chk.p05.assign(nc, {});
    chk.p50.assign(nc, {});
    chk.p95.assign(nc, {});
    chk.quantile_levels = in.quantile_levels.empty() ? default_quantile_levels() : in.quantile_levels;
    const double total = static_cast<double>(reals.size());
    std::size_t done = 0;
    for (auto r : reals) {
        if (ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, "reproduction check cancelled");
        auto vals = in.stack->read(r);
        if (!vals) return vals.error();
        ExperimentalVariogram ev;
        ev.engine = ExperimentalVariogram::Engine::Gridded;
        ev.bin_layout = BinLayout::GridSteps;
        for (std::size_t c = 0; c < nc; ++c) {
            gridded::GriddedParams p = gp;
            p.steps = {plans[c].step};
            p.nlags = plans[c].nlags;
            const auto& dc = chk.data_variogram.curves[c];
            if (in.data_variogram) {
                p.est = dc.est == Estimator::CrossSemivariogram ? Estimator::Semivariogram : dc.est;
                p.cutoff = dc.cutoff;
                // N-35: a standardised data curve (GSLIB isill = 1) is compared with
                // standardised realization curves.
                p.standardize_sill = chk.data_variogram.standardized;
            }
            JobContext inner(ctx.max_threads());
            if (plans[c].omni) {
                // Each axis at its own step, far enough to reach the largest data lag (N-9).
                std::vector<DirectionalCurve> axes;
                for (auto s : gridded::axis_steps(def)) {
                    gridded::GriddedParams pa = p;
                    pa.steps = {s};
                    pa.nlags = std::max(
                        1, static_cast<int>(std::ceil(plans[c].hmax / gridded::step_length(def, s) - 1e-9)) + 1);
                    auto one = gridded::compute(def, std::span<const float>(*vals), pa, inner);
                    if (!one) return one.error();
                    axes.push_back(std::move(one->curves.front()));
                }
                ev.curves.push_back(pool_at(axes, dc, dc.dir));
            } else {
                auto one = gridded::compute(def, std::span<const float>(*vals), p, inner);
                if (!one) return one.error();
                ev.curves.push_back(std::move(one->curves.front()));
            }
        }
        ev.nlags = ev.curves.empty() ? 0 : static_cast<int>(ev.curves.front().lags.size());
        ev.lag_spacing = ev.curves.empty() || ev.curves.front().lags.empty() ? 0.0
                                                                              : ev.curves.front().lags.front().lag_center;
        ev.standardized = in.data_variogram ? chk.data_variogram.standardized : gp.standardize_sill;
        chk.realization_variograms.push_back(std::move(ev));
        // Histogram: node quantiles.
        std::vector<double> v;
        v.reserve(vals->size());
        for (float x : *vals) {
            const double d = x;
            if (std::isfinite(d) && d >= gp.tmin && d < gp.tmax) v.push_back(d);
        }
        chk.realization_quantiles.push_back(weighted_quantiles(v, {}, chk.quantile_levels));
        ++done;
        ctx.report_progress(static_cast<double>(done) / total, "reproduction check");
    }

    // ---- envelopes at the data lags --------------------------------------------------------------
    std::vector<double> col;
    for (std::size_t c = 0; c < nc; ++c) {
        const auto& dc = chk.data_variogram.curves[c];
        for (const auto& b : dc.lags) {
            const double h = lag_distance(b);
            col.clear();
            for (const auto& ev : chk.realization_variograms) {
                const double y = interpolate(ev.curves[c], h);
                if (std::isfinite(y)) col.push_back(y);
            }
            std::sort(col.begin(), col.end());
            chk.p05[c].push_back(gridded::sorted_quantile(col, 0.05));
            chk.p50[c].push_back(gridded::sorted_quantile(col, 0.50));
            chk.p95[c].push_back(gridded::sorted_quantile(col, 0.95));
        }
    }

    // ---- data histogram ---------------------------------------------------------------------------
    if (in.data && !in.variable.empty()) {
        const Column* col_v = in.data->column(in.variable);
        if (!col_v) return make_gw_error(ErrorCode::InvalidArgument, kNoInput, "unknown column " + in.variable);
        std::vector<double> vals, w;
        const WeightSet* ws = in.weight_set ? in.data->weight_set(*in.weight_set) : nullptr;
        if (in.weight_set && !ws)
            return make_gw_error(ErrorCode::InvalidArgument, kNoInput, "unknown weight set " + *in.weight_set);
        for (std::size_t i = 0; i < col_v->values.size(); ++i) {
            const double x = col_v->values[i];
            if (!std::isfinite(x) || x < gp.tmin || x >= gp.tmax) continue;
            vals.push_back(x);
            w.push_back(ws && i < ws->w.size() ? ws->w[i] : 1.0);
        }
        chk.data_quantiles = weighted_quantiles(vals, w, chk.quantile_levels);
    }
    return chk;
}

ReproductionStats summarize(const ReproductionCheck& chk, const VariogramModel* model) {
    ReproductionStats st;
    st.realizations = chk.realization_variograms.size();
    // Data sill estimate per curve: mean of the data values over the second half of the lags.
    for (std::size_t c = 0; c < chk.data_variogram.curves.size(); ++c) {
        const auto& dc = chk.data_variogram.curves[c];
        CurveStats cs;
        cs.label = direction_label(dc.dir);
        if (c >= chk.p50.size()) {
            st.curves.push_back(cs);
            continue;
        }
        std::vector<double> dv;
        for (const auto& b : dc.lags)
            if (b.pairs > 0 && std::isfinite(b.value)) dv.push_back(b.value);
        double sill = 0;
        if (!dv.empty()) {
            const std::size_t from = dv.size() / 2;
            for (std::size_t i = from; i < dv.size(); ++i) sill += dv[i];
            sill /= static_cast<double>(dv.size() - from);
        }
        if (model) {
            const double ms = model->total_sill();
            if (std::isfinite(ms) && ms > 0 && !(sill > 0)) sill = ms;
        }
        std::size_t inside = 0, withdata = 0;
        double dev = 0, mrms = 0;
        std::size_t ndev = 0, nm = 0;
        for (std::size_t l = 0; l < dc.lags.size() && l < chk.p50[c].size(); ++l) {
            const auto& b = dc.lags[l];
            const double p50 = chk.p50[c][l];
            if (!std::isfinite(p50)) continue;
            ++cs.lags;
            if (b.pairs > 0 && std::isfinite(b.value)) {
                ++withdata;
                if (b.value >= chk.p05[c][l] - 1e-12 && b.value <= chk.p95[c][l] + 1e-12) ++inside;
                if (sill > 0) {
                    dev += std::abs(p50 - b.value) / sill;
                    ++ndev;
                }
            }
            if (model) {
                const double h = lag_distance(b);
                const double a = dc.dir.azimuth * std::numbers::pi / 180.0, d = dc.dir.dip * std::numbers::pi / 180.0;
                const double g = model->gamma(h * std::sin(a) * std::cos(d), h * std::cos(a) * std::cos(d), h * std::sin(d));
                mrms += (p50 - g) * (p50 - g);
                ++nm;
            }
        }
        cs.inside_fraction = withdata ? static_cast<double>(inside) / static_cast<double>(withdata) : kNaN;
        cs.mean_abs_rel_dev = ndev ? dev / static_cast<double>(ndev) : kNaN;
        if (model && nm) {
            const double ms = model->total_sill();
            cs.model_rms = std::sqrt(mrms / static_cast<double>(nm)) / (std::isfinite(ms) && ms > 0 ? ms : 1.0);
        }
        st.curves.push_back(cs);
    }
    // Histogram.
    const auto& lv = chk.quantile_levels;
    if (!chk.data_quantiles.empty() && !chk.realization_quantiles.empty() && chk.data_quantiles.size() == lv.size()) {
        auto level_index = [&](double p) {
            std::size_t best = 0;
            for (std::size_t i = 1; i < lv.size(); ++i)
                if (std::abs(lv[i] - p) < std::abs(lv[best] - p)) best = i;
            return best;
        };
        const double spread = chk.data_quantiles[level_index(0.95)] - chk.data_quantiles[level_index(0.05)];
        std::size_t inside = 0, n = 0;
        std::vector<double> col;
        for (std::size_t k = 0; k < lv.size(); ++k) {
            col.clear();
            for (const auto& rq : chk.realization_quantiles)
                if (k < rq.size() && std::isfinite(rq[k])) col.push_back(rq[k]);
            if (col.empty() || !std::isfinite(chk.data_quantiles[k])) continue;
            std::sort(col.begin(), col.end());
            const double lo = gridded::sorted_quantile(col, 0.05), hi = gridded::sorted_quantile(col, 0.95);
            const double med = gridded::sorted_quantile(col, 0.5);
            const double dq = chk.data_quantiles[k];
            ++n;
            if (dq >= lo - 1e-12 && dq <= hi + 1e-12) ++inside;
            if (spread > 0 && lv[k] >= 0.05 - 1e-9 && lv[k] <= 0.95 + 1e-9)
                st.hist_max_abs_dev = std::max(st.hist_max_abs_dev, std::abs(med - dq) / spread);
            if (std::abs(lv[k] - 0.5) < 1e-9) {
                st.data_median = dq;
                st.realization_median = med;
            }
        }
        st.hist_inside_fraction = n ? static_cast<double>(inside) / static_cast<double>(n) : kNaN;
    }
    return st;
}

}  // namespace gw::engines::reproduction
