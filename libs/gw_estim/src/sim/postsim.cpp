// postsim — node-wise post-processing of a realization stack (WS11):
// E-type and conditional variance, probability and conditional means above /
// below a cutoff, quantiles and symmetric probability intervals. Written from
// the method (Deutsch & Journel 1998, §VI.2.6); no GSLIB code is translated.
#include "gw/estim/sim.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace gw::estim {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// z at cdf p of sorted values v (each value owns probability 1/n centred on it).
double local_quantile(const std::vector<double>& v, double p) {
    const std::size_t n = v.size();
    if (n == 0) return kNaN;
    const double pos = p * static_cast<double>(n) - 0.5;
    if (pos <= 0.0) return v.front();
    if (pos >= static_cast<double>(n - 1)) return v.back();
    const auto i = static_cast<std::size_t>(std::floor(pos));
    const double f = pos - static_cast<double>(i);
    return v[i] + f * (v[i + 1] - v[i]);
}

}  // namespace

Result<Grid> postsim(const GridStack& stack, const PostsimParams& p, JobContext& ctx) {
    using Out = PostsimParams::Output;
    const GridDef& def = stack.def();
    const std::int64_t nreal = stack.realizations();
    if (nreal < 1) return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "postsim: empty realization stack");
    if ((p.output == Out::Quantile || p.output == Out::Interval) && !(p.param >= 0.0 && p.param <= 1.0))
        return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "postsim: the probability must be in [0, 1]");
    const auto cells = static_cast<std::size_t>(def.cell_count());
    const auto inside = [&](double v) { return !std::isnan(v) && v >= p.tmin && v < p.tmax; };

    // Streaming moments (all options report the variance).
    std::vector<double> mean(cells, 0.0), m2(cells, 0.0), sum_hi(cells, 0.0), sum_lo(cells, 0.0);
    std::vector<std::int64_t> cnt(cells, 0), cnt_hi(cells, 0);
    const bool need_values = p.output == Out::Quantile || p.output == Out::Interval;
    // Node-major values for the quantile options, processed in blocks of nodes
    // so that at most ~32 M values are held.
    const std::size_t block =
        need_values ? std::max<std::size_t>(1, (std::size_t{32} << 20) / static_cast<std::size_t>(nreal)) : cells;
    Grid g;
    g.def = def;
    std::vector<double> q1(need_values ? cells : 0, kNaN), q2(need_values ? cells : 0, kNaN);
    const std::size_t passes = need_values ? (cells + block - 1) / block : 1;
    std::vector<std::vector<double>> vals;
    for (std::size_t pass = 0; pass < passes; ++pass) {
        const std::size_t b = pass * block, e = std::min(cells, b + block);
        if (need_values) vals.assign(e - b, {});
        for (std::int64_t r = 0; r < nreal; ++r) {
            if (ctx.is_cancelled()) return gs::core::make_error(ErrorCode::Cancelled, "cancelled");
            auto v = stack.read(r);
            if (!v) return v.error();
            for (std::size_t i = b; i < e; ++i) {
                const double x = static_cast<double>((*v)[i]);
                if (!inside(x)) continue;
                if (need_values) vals[i - b].push_back(x);
                const auto c = ++cnt[i];
                const double d = x - mean[i];
                mean[i] += d / static_cast<double>(c);
                m2[i] += d * (x - mean[i]);
                if (x > p.param) {
                    ++cnt_hi[i];
                    sum_hi[i] += x;
                } else {
                    sum_lo[i] += x;
                }
            }
            ctx.report_progress((static_cast<double>(pass) + static_cast<double>(r + 1) / static_cast<double>(nreal)) /
                                    static_cast<double>(passes),
                                "postsim");
        }
        if (need_values) {
            for (std::size_t i = b; i < e; ++i) {
                auto& vv = vals[i - b];
                if (vv.empty()) continue;
                std::sort(vv.begin(), vv.end());
                if (p.output == Out::Quantile) {
                    q1[i] = local_quantile(vv, p.param);
                } else {
                    q1[i] = local_quantile(vv, 0.5 * (1.0 - p.param));
                    q2[i] = local_quantile(vv, 0.5 * (1.0 + p.param));
                }
            }
        }
    }
    std::vector<double> var(cells, kNaN);
    for (std::size_t i = 0; i < cells; ++i) {
        if (cnt[i] == 0) {
            mean[i] = kNaN;
            continue;
        }
        var[i] = m2[i] / static_cast<double>(cnt[i]);   // population variance
    }
    switch (p.output) {
        case Out::EtypeVariance:
            g.band_names = {"etype", "variance"};
            g.bands = {std::move(mean), std::move(var)};
            break;
        case Out::Probability: {
            std::vector<double> prob(cells, kNaN), mhi(cells, kNaN), mlo(cells, kNaN);
            for (std::size_t i = 0; i < cells; ++i) {
                if (cnt[i] == 0) continue;
                prob[i] = static_cast<double>(cnt_hi[i]) / static_cast<double>(cnt[i]);
                if (cnt_hi[i] > 0) mhi[i] = sum_hi[i] / static_cast<double>(cnt_hi[i]);
                if (cnt_hi[i] < cnt[i]) mlo[i] = sum_lo[i] / static_cast<double>(cnt[i] - cnt_hi[i]);
            }
            g.band_names = {"prob_above", "mean_above", "mean_below", "variance"};
            g.bands = {std::move(prob), std::move(mhi), std::move(mlo), std::move(var)};
            break;
        }
        case Out::Quantile:
            g.band_names = {"quantile", "variance"};
            g.bands = {std::move(q1), std::move(var)};
            break;
        case Out::Interval:
            g.band_names = {"lower", "upper", "variance"};
            g.bands = {std::move(q1), std::move(q2), std::move(var)};
            break;
    }
    ctx.report_progress(1.0, "postsim");
    return g;
}

}  // namespace gw::estim
