// native gridded experimental variograms (WS12): grid steps, the per-band
// computation, ensemble envelopes. See gw/engines/gridded.hpp.
#include "gw/engines/gridded.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>

namespace gw::engines::gridded {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool supported(Estimator e) noexcept {
    switch (e) {
        case Estimator::Semivariogram:
        case Estimator::StandardizedSemivariogram:
        case Estimator::Covariance:
        case Estimator::Correlogram:
        case Estimator::Madogram:
        case Estimator::Indicator: return true;
        default: return false;
    }
}

struct Accum {
    std::int64_t n = 0;
    double sd2 = 0, sad = 0, sh = 0, st = 0, shh = 0, stt = 0, sht = 0;
};

template <class T>
Result<ExperimentalVariogram> compute_impl(const GridDef& def, std::span<const T> values, const GriddedParams& p,
                                           JobContext& ctx) {
    if (auto v = def.validate(); !v) return v.error();
    if (static_cast<std::int64_t>(values.size()) != def.cell_count())
        return make_gw_error(ErrorCode::InvalidArgument, kMismatch,
                             "band has " + std::to_string(values.size()) + " values, the grid " +
                                 std::to_string(def.cell_count()) + " cells");
    if (p.nlags < 1) return make_gw_error(ErrorCode::InvalidArgument, kBadStep, "nlags must be >= 1");
    if (!supported(p.est)) return not_implemented("this estimator in the gridded engine");
    std::vector<GridStep> steps = p.steps.empty() ? default_steps(def, false) : p.steps;
    for (const auto& s : steps)
        if (s.dx == 0 && s.dy == 0 && s.dz == 0)
            return make_gw_error(ErrorCode::InvalidArgument, kBadStep, "a grid step must not be (0, 0, 0)");

    // Valid values (trimming, indicator transform) as doubles; NaN = excluded.
    const std::size_t n = values.size();
    std::vector<double> v(n);
    double s1 = 0, s2 = 0;
    std::int64_t nv = 0;
    for (std::size_t i = 0; i < n; ++i) {
        double x = static_cast<double>(values[i]);
        if (!std::isfinite(x) || x < p.tmin || x >= p.tmax) {
            v[i] = kNaN;
            continue;
        }
        if (p.est == Estimator::Indicator) x = indicator_code(x, p.cutoff);   // cdf convention (D-05)
        v[i] = x;
        s1 += x;
        s2 += x * x;
        ++nv;
    }
    double variance = 0.0;
    if (nv > 1) {
        const double m = s1 / static_cast<double>(nv);
        variance = std::max(0.0, s2 / static_cast<double>(nv) - m * m);
    }

    ExperimentalVariogram out;
    out.engine = ExperimentalVariogram::Engine::Gridded;
    out.bin_layout = BinLayout::GridSteps;
    out.standardized = p.standardize_sill && (p.est == Estimator::Semivariogram || p.est == Estimator::Indicator);
    out.nlags = p.nlags;
    const auto nx = def.nx, ny = def.ny, nz = def.nz;
    const double total = static_cast<double>(steps.size()) * p.nlags;
    double done = 0;
    for (const auto& s : steps) {
        DirectionalCurve c;
        c.dir = step_direction(def, s);
        c.est = p.est == Estimator::StandardizedSemivariogram ? Estimator::StandardizedSemivariogram : p.est;
        c.head = c.tail = p.variable;
        c.cutoff = p.est == Estimator::Indicator ? p.cutoff : 0.0;
        const double len = step_length(def, s);
        for (int k = 1; k <= p.nlags; ++k) {
            if (ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, "gridded variogram cancelled");
            const std::int64_t ox = static_cast<std::int64_t>(s.dx) * k, oy = static_cast<std::int64_t>(s.dy) * k,
                               oz = static_cast<std::int64_t>(s.dz) * k;
            Accum a;
            if (std::llabs(ox) < nx && std::llabs(oy) < ny && std::llabs(oz) < nz) {
                const std::int64_t x0 = std::max<std::int64_t>(0, -ox), x1 = std::min(nx, nx - ox);
                const std::int64_t y0 = std::max<std::int64_t>(0, -oy), y1 = std::min(ny, ny - oy);
                const std::int64_t z0 = std::max<std::int64_t>(0, -oz), z1 = std::min(nz, nz - oz);
                const std::int64_t off = ox + nx * (oy + ny * oz);
                for (std::int64_t iz = z0; iz < z1; ++iz)
                    for (std::int64_t iy = y0; iy < y1; ++iy) {
                        const std::int64_t row = nx * (iy + ny * iz);
                        for (std::int64_t ix = x0; ix < x1; ++ix) {
                            const double t = v[static_cast<std::size_t>(row + ix)];       // tail: u
                            const double h = v[static_cast<std::size_t>(row + ix + off)]; // head: u + h
                            if (std::isnan(t) || std::isnan(h)) continue;
                            const double d = h - t;
                            ++a.n;
                            a.sd2 += d * d;
                            a.sad += std::abs(d);
                            a.sh += h;
                            a.st += t;
                            a.shh += h * h;
                            a.stt += t * t;
                            a.sht += h * t;
                        }
                    }
            }
            LagBin b;
            b.lag_center = b.mean_distance = len * k;
            b.pairs = a.n;
            b.weight_sum = static_cast<double>(a.n);
            if (a.n > 0) {
                const double N = static_cast<double>(a.n);
                b.head_mean = a.sh / N;
                b.tail_mean = a.st / N;
                b.head_var = std::max(0.0, a.shh / N - b.head_mean * b.head_mean);
                b.tail_var = std::max(0.0, a.stt / N - b.tail_mean * b.tail_mean);
                const double cov = a.sht / N - b.head_mean * b.tail_mean;
                switch (p.est) {
                    case Estimator::Covariance: b.value = cov; break;
                    case Estimator::Correlogram: {
                        const double den = std::sqrt(b.head_var * b.tail_var);
                        b.value = den > 0 ? cov / den : kNaN;
                        break;
                    }
                    case Estimator::Madogram: b.value = a.sad / (2.0 * N); break;
                    default: b.value = a.sd2 / (2.0 * N); break;
                }
                // N-34: StandardizedSemivariogram is γ / (σ_head·σ_tail) per lag, as in the vw
                // and gs engines; standardize_sill (GSLIB isill) divides by the global variance.
                if (p.est == Estimator::StandardizedSemivariogram) {
                    const double den = std::sqrt(b.head_var * b.tail_var);
                    b.value = den > 0 ? b.value / den : kNaN;
                } else if (p.standardize_sill && (p.est == Estimator::Semivariogram || p.est == Estimator::Indicator)) {
                    b.value = variance > 0 ? b.value / variance : kNaN;
                }
            } else {
                b.value = kNaN;
                b.head_var = b.tail_var = kNaN;
            }
            c.lags.push_back(b);
            done += 1;
            ctx.report_progress(done / total, "gridded variogram");
        }
        out.curves.push_back(std::move(c));
    }
    // Lag spacing: the first curve's step length (curves may differ).
    out.lag_spacing = steps.empty() ? 0.0 : step_length(def, steps.front());
    out.lag_tol = 0.0;
    return out;
}

}  // namespace

std::vector<GridStep> axis_steps(const GridDef& def) {
    std::vector<GridStep> s;
    if (def.nx > 1 || (def.ny == 1 && def.nz == 1)) s.push_back({1, 0, 0});
    if (def.ny > 1) s.push_back({0, 1, 0});
    if (def.nz > 1) s.push_back({0, 0, 1});
    return s;
}

std::vector<GridStep> diagonal_steps(const GridDef& def) {
    std::vector<GridStep> s;
    if (def.nx > 1 && def.ny > 1) {
        s.push_back({1, 1, 0});
        s.push_back({1, -1, 0});
    }
    if (def.nz > 1) {
        if (def.nx > 1) {
            s.push_back({1, 0, 1});
            s.push_back({1, 0, -1});
        }
        if (def.ny > 1) {
            s.push_back({0, 1, 1});
            s.push_back({0, 1, -1});
        }
        if (def.nx > 1 && def.ny > 1) {
            s.push_back({1, 1, 1});
            s.push_back({1, -1, 1});
            s.push_back({1, 1, -1});
            s.push_back({1, -1, -1});
        }
    }
    return s;
}

std::vector<GridStep> default_steps(const GridDef& def, bool diagonals) {
    auto s = axis_steps(def);
    if (diagonals) {
        auto d = diagonal_steps(def);
        s.insert(s.end(), d.begin(), d.end());
    }
    return s;
}

double step_length(const GridDef& def, GridStep s) noexcept {
    const double x = s.dx * def.xsiz, y = s.dy * def.ysiz, z = s.dz * def.zsiz;
    return std::sqrt(x * x + y * y + z * z);
}

Direction3 step_direction(const GridDef& def, GridStep s) noexcept {
    const double x = s.dx * def.xsiz, y = s.dy * def.ysiz, z = s.dz * def.zsiz;
    const double len = std::sqrt(x * x + y * y + z * z);
    Direction3 d;
    d.az_tol = 0.0;
    d.dip_tol = 0.0;
    d.bandh = 0.0;
    d.bandv = 0.0;
    if (len <= 0) return d;
    const double h = std::sqrt(x * x + y * y);
    double az = h > 0 ? std::atan2(x, y) * 180.0 / std::numbers::pi : 0.0;
    if (az < 0) az += 360.0;
    if (az >= 360.0) az -= 360.0;
    d.azimuth = az;
    d.dip = std::atan2(z, h) * 180.0 / std::numbers::pi;
    return d;
}

GridStep nearest_step(const GridDef& def, const Direction3& dir, double lag_spacing) noexcept {
    const double a = dir.azimuth * std::numbers::pi / 180.0, dp = dir.dip * std::numbers::pi / 180.0;
    const double ux = std::sin(a) * std::cos(dp), uy = std::cos(a) * std::cos(dp), uz = std::sin(dp);
    GridStep best{1, 0, 0};
    double best_cos = -1.0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0 && dz == 0) continue;
                if ((dz != 0 && def.nz == 1) || (dy != 0 && def.ny == 1) || (dx != 0 && def.nx == 1)) continue;
                const GridStep s{dx, dy, dz};
                const double len = step_length(def, s);
                const double c = std::abs((dx * def.xsiz * ux + dy * def.ysiz * uy + dz * def.zsiz * uz) / len);
                if (c > best_cos + 1e-12) {
                    best_cos = c;
                    best = s;
                }
            }
    // Canonical sign: first non-zero component positive.
    if (best.dx < 0 || (best.dx == 0 && (best.dy < 0 || (best.dy == 0 && best.dz < 0)))) {
        best.dx = -best.dx;
        best.dy = -best.dy;
        best.dz = -best.dz;
    }
    if (lag_spacing > 0) {
        const double len = step_length(def, best);
        const int k = std::max(1, static_cast<int>(std::lround(lag_spacing / len)));
        best.dx *= k;
        best.dy *= k;
        best.dz *= k;
    }
    return best;
}

Result<ExperimentalVariogram> compute(const GridDef& def, std::span<const double> values, const GriddedParams& p,
                                      JobContext& ctx) {
    return compute_impl<double>(def, values, p, ctx);
}

Result<ExperimentalVariogram> compute(const GridDef& def, std::span<const float> values, const GriddedParams& p,
                                      JobContext& ctx) {
    return compute_impl<float>(def, values, p, ctx);
}

double sorted_quantile(std::span<const double> s, double p) noexcept {
    if (s.empty()) return kNaN;
    if (s.size() == 1) return s.front();
    p = std::clamp(p, 0.0, 1.0);
    const double h = p * static_cast<double>(s.size() - 1);
    const auto lo = static_cast<std::size_t>(std::floor(h));
    const std::size_t hi = std::min(lo + 1, s.size() - 1);
    return s[lo] + (h - static_cast<double>(lo)) * (s[hi] - s[lo]);
}

Result<Envelope> envelope(std::span<const ExperimentalVariogram> evs) {
    Envelope e;
    if (evs.empty()) return e;
    const auto& ref = evs.front();
    for (const auto& ev : evs) {
        if (ev.curves.size() != ref.curves.size())
            return make_gw_error(ErrorCode::InvalidArgument, kMismatch, "variograms have different curve counts");
        for (std::size_t c = 0; c < ev.curves.size(); ++c)
            if (ev.curves[c].lags.size() != ref.curves[c].lags.size())
                return make_gw_error(ErrorCode::InvalidArgument, kMismatch, "variograms have different lag counts");
    }
    const std::size_t nc = ref.curves.size();
    e.mean.resize(nc);
    e.p05.resize(nc);
    e.p50.resize(nc);
    e.p95.resize(nc);
    std::vector<double> col;
    for (std::size_t c = 0; c < nc; ++c) {
        const std::size_t nl = ref.curves[c].lags.size();
        for (std::size_t l = 0; l < nl; ++l) {
            col.clear();
            for (const auto& ev : evs) {
                const auto& b = ev.curves[c].lags[l];
                if (b.pairs > 0 && std::isfinite(b.value)) col.push_back(b.value);
            }
            std::sort(col.begin(), col.end());
            double m = kNaN;
            if (!col.empty()) {
                m = 0;
                for (double x : col) m += x;
                m /= static_cast<double>(col.size());
            }
            e.mean[c].push_back(m);
            e.p05[c].push_back(sorted_quantile(col, 0.05));
            e.p50[c].push_back(sorted_quantile(col, 0.50));
            e.p95[c].push_back(sorted_quantile(col, 0.95));
        }
    }
    return e;
}

Result<EnsembleVariograms> compute_stack(const GridStack& stack, std::span<const std::int64_t> reals,
                                         const GriddedParams& p, JobContext& ctx) {
    EnsembleVariograms out;
    if (reals.empty()) {
        for (std::int64_t i = 0; i < stack.realizations(); ++i) out.realizations.push_back(i);
    } else {
        out.realizations.assign(reals.begin(), reals.end());
    }
    if (out.realizations.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kBadValues, "the stack has no realizations");
    for (auto r : out.realizations)
        if (r < 0 || r >= stack.realizations())
            return make_gw_error(ErrorCode::InvalidArgument, kBadValues,
                                 "realization " + std::to_string(r + 1) + " is not in the stack");
    const double total = static_cast<double>(out.realizations.size());
    std::size_t i = 0;
    for (auto r : out.realizations) {
        if (ctx.is_cancelled()) return make_error(ErrorCode::Cancelled, "gridded variogram cancelled");
        auto vals = stack.read(r);
        if (!vals) return vals.error();
        JobContext inner(ctx.max_threads());
        auto ev = compute(stack.def(), std::span<const float>(*vals), p, inner);
        if (!ev) return ev.error();
        out.per_realization.push_back(std::move(*ev));
        ++i;
        ctx.report_progress(static_cast<double>(i) / total, "realization variograms");
    }
    auto env = envelope(out.per_realization);
    if (!env) return env.error();
    out.env = std::move(*env);
    out.mean = out.per_realization.front();
    for (std::size_t c = 0; c < out.mean.curves.size(); ++c)
        for (std::size_t l = 0; l < out.mean.curves[c].lags.size(); ++l) {
            auto& b = out.mean.curves[c].lags[l];
            std::int64_t pairs = 0;
            for (const auto& ev : out.per_realization) pairs += ev.curves[c].lags[l].pairs;
            b.pairs = pairs;
            b.weight_sum = static_cast<double>(pairs);
            b.value = out.env.mean[c][l];
            b.head_mean = b.tail_mean = kNaN;
            b.head_var = b.tail_var = kNaN;
        }
    return out;
}

Result<Lattice> infer_lattice(const Dataset& data, double rel_tol) {
    auto coord = [&](ColumnRole r) -> const Column* {
        auto it = data.roles.find(r);
        if (it == data.roles.end() || it->second.empty()) return nullptr;
        const auto idx = it->second.front();
        return idx < data.columns.size() ? &data.columns[idx] : nullptr;
    };
    const Column* cx = coord(ColumnRole::X);
    const Column* cy = coord(ColumnRole::Y);
    const Column* cz = coord(ColumnRole::Z);
    if (!cx) return make_gw_error(ErrorCode::InvalidArgument, kNotRegular, "the dataset has no X column");
    const std::size_t rows = data.row_count();
    struct Axis {
        double mn = 0, siz = 1;
        std::int64_t n = 1;
    };
    auto fit_axis = [&](const Column* c, Axis& ax) -> Result<void> {
        if (!c) return {};
        std::vector<double> u;
        for (double x : c->values)
            if (std::isfinite(x)) u.push_back(x);
        if (u.empty()) return make_gw_error(ErrorCode::InvalidArgument, kNotRegular, "no coordinates in " + c->name);
        std::sort(u.begin(), u.end());
        const double span = u.back() - u.front();
        const double tol0 = std::max(1e-12, std::abs(u.back()) * 1e-12) + span * rel_tol;
        std::vector<double> uniq;
        for (double x : u)
            if (uniq.empty() || x - uniq.back() > tol0) uniq.push_back(x);
        ax.mn = uniq.front();
        if (uniq.size() == 1) {
            ax.n = 1;
            ax.siz = 1.0;
            return {};
        }
        double mind = std::numeric_limits<double>::infinity();
        for (std::size_t i = 1; i < uniq.size(); ++i) mind = std::min(mind, uniq[i] - uniq[i - 1]);
        ax.siz = mind;
        const double tol = std::max(tol0, mind * rel_tol * 10.0);
        for (double x : uniq) {
            const double k = (x - ax.mn) / mind;
            if (std::abs(k - std::round(k)) * mind > tol)
                return make_gw_error(ErrorCode::InvalidArgument, kNotRegular,
                                     c->name + " values are not on a regular spacing");
        }
        ax.n = static_cast<std::int64_t>(std::llround((uniq.back() - ax.mn) / mind)) + 1;
        return {};
    };
    Axis ax, ay, az;
    if (auto r = fit_axis(cx, ax); !r) return r.error();
    if (auto r = fit_axis(cy, ay); !r) return r.error();
    if (auto r = fit_axis(cz, az); !r) return r.error();
    // Equal cell sizes along axes with a single coordinate value are copied
    // from a neighbouring axis so step lengths stay meaningful.
    if (ay.n == 1) ay.siz = ax.siz;
    if (az.n == 1) az.siz = ax.siz;
    Lattice lat;
    lat.def.nx = ax.n;
    lat.def.ny = ay.n;
    lat.def.nz = az.n;
    lat.def.xmn = ax.mn;
    lat.def.ymn = ay.mn;
    lat.def.zmn = az.mn;
    lat.def.xsiz = ax.siz;
    lat.def.ysiz = ay.siz;
    lat.def.zsiz = az.siz;
    if (lat.def.cell_count() > static_cast<std::int64_t>(rows) * 64 + 1024)
        return make_gw_error(ErrorCode::InvalidArgument, kNotRegular,
                             "the points fill too little of their lattice to be a grid");
    lat.cell_of_row.assign(rows, -1);
    auto at = [](const Column* c, std::size_t i) { return c ? c->values[i] : 0.0; };
    for (std::size_t i = 0; i < rows; ++i) {
        const double x = at(cx, i), y = at(cy, i), z = at(cz, i);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        const auto ix = std::llround((x - ax.mn) / ax.siz);
        const auto iy = cy ? std::llround((y - ay.mn) / ay.siz) : 0;
        const auto iz = cz ? std::llround((z - az.mn) / az.siz) : 0;
        lat.cell_of_row[i] = lat.def.index(ix, iy, iz);
    }
    return lat;
}

}  // namespace gw::engines::gridded
