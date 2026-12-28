// Shared internals of native sgsim / sisim (WS11): random numbers, normal
// scores, data extraction and assignment, node template, random path,
// neighbourhood, kriging solve and the realization driver. Written from the
// method (Deutsch & Journel 1998, chapters II and V); no GSLIB code is
// translated.
#include "sim_common.hpp"

#include <Eigen/Cholesky>
#include <Eigen/LU>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <mutex>
#include <new>
#include <numbers>
#include <numeric>
#include <thread>

namespace gw::estim {

// ---- normal distribution -------------------------------------------------------------------

double normal_cdf(double y) noexcept {
    return 0.5 * std::erfc(-y / std::numbers::sqrt2);
}

double normal_quantile(double p) noexcept {
    if (std::isnan(p)) return sim::kNaN;
    if (p <= 0.0) return -std::numeric_limits<double>::infinity();
    if (p >= 1.0) return std::numeric_limits<double>::infinity();
    // Rational approximation (P. J. Acklam), relative error 1.2e-9, refined
    // by one Halley step on the exact cdf.
    static constexpr double a[6] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                                    1.383577518672690e+02,  -3.066479806614716e+01, 2.506628277459239e+00};
    static constexpr double b[5] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                                    6.680131188771972e+01,  -1.328068155288572e+01};
    static constexpr double c[6] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                                    -2.549732539343734e+00, 4.374664141464968e+00,  2.938163982698783e+00};
    static constexpr double d[4] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00,
                                    3.754408661907416e+00};
    constexpr double plow = 0.02425;
    double x;
    if (p < plow) {
        const double q = std::sqrt(-2.0 * std::log(p));
        x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else if (p <= 1.0 - plow) {
        const double q = p - 0.5, r = q * q;
        x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
            (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
    } else {
        const double q = std::sqrt(-2.0 * std::log1p(-p));
        x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    }
    // Halley step: e = Phi(x) - p (upper half through the complement for accuracy).
    const double e = p < 0.5 ? normal_cdf(x) - p : (1.0 - p) - 0.5 * std::erfc(x / std::numbers::sqrt2);
    const double u = e * std::sqrt(2.0 * std::numbers::pi) * std::exp(0.5 * x * x);
    x = x - u / (1.0 + 0.5 * x * u);
    return x;
}

// ---- normal-score table --------------------------------------------------------------------------

double forward_transform(const TransformTable& t, double z) noexcept {
    const auto& tab = t.table;
    if (tab.empty() || std::isnan(z)) return sim::kNaN;
    if (z <= tab.front().first) {
        // Average the scores of tied first entries.
        double s = 0.0;
        std::size_t n = 0;
        for (const auto& e : tab) {
            if (e.first != tab.front().first) break;
            s += e.second;
            ++n;
        }
        return s / static_cast<double>(n);
    }
    if (z >= tab.back().first) {
        double s = 0.0;
        std::size_t n = 0;
        for (auto it = tab.rbegin(); it != tab.rend() && it->first == tab.back().first; ++it) {
            s += it->second;
            ++n;
        }
        return s / static_cast<double>(n);
    }
    // First entry with z_j >= z.
    const auto hi = std::lower_bound(tab.begin(), tab.end(), z, [](const auto& e, double v) { return e.first < v; });
    if (hi->first == z) {
        double s = 0.0;
        std::size_t n = 0;
        for (auto it = hi; it != tab.end() && it->first == z; ++it) {
            s += it->second;
            ++n;
        }
        return s / static_cast<double>(n);
    }
    const auto lo = hi - 1;
    const double f = (z - lo->first) / (hi->first - lo->first);
    return lo->second + f * (hi->second - lo->second);
}

namespace {

// Interpolation between (x0, z0) and (x1, z1) with an exponent on the
// normalised abscissa (1 = linear).
double interp_pow(double x0, double x1, double z0, double z1, double x, double expo) noexcept {
    if (!(x1 - x0 > 1e-20)) return 0.5 * (z0 + z1);
    const double f = std::clamp((x - x0) / (x1 - x0), 0.0, 1.0);
    return z0 + (z1 - z0) * (expo == 1.0 ? f : std::pow(f, expo));
}

}  // namespace

double back_transform(const TransformTable& t, double y) noexcept {
    const auto& tab = t.table;
    if (tab.empty() || std::isnan(y)) return sim::kNaN;
    const double zlo = tab.front().first, ylo = tab.front().second;
    const double zhi = tab.back().first, yhi = tab.back().second;
    double z;
    if (y <= ylo) {
        // Lower tail between (cdf 0, zmin) and (G(y1), z1), in cdf space.
        const double g = normal_cdf(y), g1 = normal_cdf(ylo);
        switch (t.lower.option) {
            case 1: z = interp_pow(0.0, g1, t.zmin, zlo, g, 1.0); break;
            case 2: z = interp_pow(0.0, g1, t.zmin, zlo, g, 1.0 / t.lower.param); break;
            default: z = zlo; break;
        }
    } else if (y >= yhi) {
        const double g = normal_cdf(y), gn = normal_cdf(yhi);
        switch (t.upper.option) {
            case 1: z = interp_pow(gn, 1.0, zhi, t.zmax, g, 1.0); break;
            case 2: z = interp_pow(gn, 1.0, zhi, t.zmax, g, 1.0 / t.upper.param); break;
            case 4: {
                // Hyperbolic: 1 - F(z) = lambda / z^omega through (zn, G(yn)).
                const double w = t.upper.param;
                const double tail_n = 0.5 * std::erfc(yhi / std::numbers::sqrt2);
                const double tail = 0.5 * std::erfc(y / std::numbers::sqrt2);
                const double lambda = std::pow(zhi, w) * tail_n;
                z = tail > 0.0 ? std::pow(lambda / tail, 1.0 / w) : t.zmax;
                break;
            }
            default: z = zhi; break;
        }
    } else {
        // Largest entry with y_j <= y, then linear interpolation to the next.
        auto it = std::upper_bound(tab.begin(), tab.end(), y, [](double v, const auto& e) { return v < e.second; });
        const std::size_t j = std::clamp<std::size_t>(static_cast<std::size_t>(it - tab.begin()), 1, tab.size() - 1);
        z = interp_pow(tab[j - 1].second, tab[j].second, tab[j - 1].first, tab[j].first, y, 1.0);
    }
    return std::clamp(z, std::min(t.zmin, zlo), std::max(t.zmax, zhi));
}

Result<TransformTable> normal_score_table(std::span<const double> values, std::span<const double> weights) {
    if (values.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "normal-score table: no values");
    if (!weights.empty() && weights.size() != values.size())
        return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "normal-score table: weights differ in size");
    std::vector<std::size_t> idx(values.size());
    std::iota(idx.begin(), idx.end(), std::size_t{0});
    std::stable_sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return values[a] < values[b]; });
    double total = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double w = weights.empty() ? 1.0 : weights[i];
        if (!(w >= 0.0) || !std::isfinite(w))
            return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "normal-score table: invalid weight");
        total += w;
    }
    if (!(total > 0.0))
        return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, "normal-score table: zero total weight");
    TransformTable t;
    t.kind = TransformTable::Kind::NormalScore;
    t.table.reserve(values.size());
    double cum = 0.0;
    std::size_t i = 0;
    while (i < idx.size()) {
        // Ties share the score of the centre of their joint cdf interval.
        std::size_t j = i;
        double wsum = 0.0;
        while (j < idx.size() && values[idx[j]] == values[idx[i]]) {
            wsum += weights.empty() ? 1.0 : weights[idx[j]];
            ++j;
        }
        const double p = std::clamp((cum + 0.5 * wsum) / total, 1e-12, 1.0 - 1e-12);
        const double y = normal_quantile(p);
        for (std::size_t k = i; k < j; ++k) t.table.emplace_back(values[idx[k]], y);
        cum += wsum;
        i = j;
    }
    t.zmin = t.table.front().first;
    t.zmax = t.table.back().first;
    return t;
}

}  // namespace gw::estim

namespace gw::estim::sim {

// ---- Rng ---------------------------------------------------------------------------------------------

namespace {
std::uint64_t splitmix(std::uint64_t& x) noexcept {
    std::uint64_t z = (x += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
inline std::uint64_t rotl(std::uint64_t x, int k) noexcept {
    return (x << k) | (x >> (64 - k));
}
}  // namespace

Rng::Rng(std::uint64_t seed, std::uint64_t stream) noexcept {
    std::uint64_t x = seed;
    const std::uint64_t h = splitmix(x);
    x = h ^ (stream * 0xD1B54A32D192ED03ull + 0x632BE59BD9B4E019ull);
    for (auto& s : s_) s = splitmix(x);
    if ((s_[0] | s_[1] | s_[2] | s_[3]) == 0) s_[0] = 1;
}

std::uint64_t Rng::next() noexcept {
    const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
}

double Rng::uniform() noexcept {
    return (static_cast<double>(next() >> 11) + 0.5) * 0x1.0p-53;
}

double Rng::normal() noexcept {
    return normal_quantile(uniform());
}

std::uint64_t Rng::below(std::uint64_t n) noexcept {
    // Rejection sampling (unbiased).
    if (n <= 1) return 0;
    const std::uint64_t lim = (~std::uint64_t{0}) - ((~std::uint64_t{0}) % n);
    std::uint64_t v;
    do {
        v = next();
    } while (v >= lim);
    return v % n;
}

// ---- samples --------------------------------------------------------------------------------------------

Result<Samples> extract_samples(const Dataset& data, const std::string& variable, double tmin, double tmax,
                                const std::optional<std::string>& weight_set, double z_default) {
    const auto col_of = [&](ColumnRole r) -> const Column* {
        const auto it = data.roles.find(r);
        if (it == data.roles.end() || it->second.empty()) return nullptr;
        const std::size_t i = it->second.front();
        return i < data.columns.size() ? &data.columns[i] : nullptr;
    };
    const Column* cx = col_of(ColumnRole::X);
    const Column* cy = col_of(ColumnRole::Y);
    const Column* cz = col_of(ColumnRole::Z);
    const Column* cv = data.column(variable);
    if (!cx || !cy) return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "dataset has no X/Y columns");
    if (!cv) return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "no column named '" + variable + "'");
    const WeightSet* ws = nullptr;
    if (weight_set) {
        ws = data.weight_set(*weight_set);
        if (!ws)
            return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "no weight set named '" + *weight_set + "'");
    }
    std::size_t n = std::min(cx->values.size(), std::min(cy->values.size(), cv->values.size()));
    if (cz) n = std::min(n, cz->values.size());
    if (ws) n = std::min(n, ws->w.size());
    Samples s;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = cx->values[i], y = cy->values[i], z = cz ? cz->values[i] : z_default, v = cv->values[i];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(v)) continue;
        if (v < tmin || v >= tmax) continue;
        const double w = ws ? ws->w[i] : 1.0;
        if (!std::isfinite(w) || w < 0.0) continue;
        s.x.push_back(x);
        s.y.push_back(y);
        s.z.push_back(z);
        s.v.push_back(v);
        s.w.push_back(w);
        s.rows.push_back(i);
    }
    return s;
}

// ---- grid ----------------------------------------------------------------------------------------------------

NodeGrid make_node_grid(const GridDef& d) {
    NodeGrid g;
    g.def = d;
    g.nx = d.nx;
    g.ny = d.ny;
    g.nz = d.nz;
    g.n = d.cell_count();
    return g;
}

Assignment assign_data(const NodeGrid& g, const Samples& s, bool assign) {
    Assignment a;
    a.node_datum.assign(static_cast<std::size_t>(g.n), -1);
    if (!assign) {
        a.free_data.resize(s.v.size());
        std::iota(a.free_data.begin(), a.free_data.end(), std::size_t{0});
        return a;
    }
    std::vector<double> best(static_cast<std::size_t>(g.n), std::numeric_limits<double>::infinity());
    const auto cell = [](double c, double mn, double siz, std::int64_t n) -> std::int64_t {
        const double f = std::floor((c - mn) / siz + 0.5);
        if (!(f >= 0.0) || f >= static_cast<double>(n)) return -1;
        return static_cast<std::int64_t>(f);
    };
    for (std::size_t i = 0; i < s.v.size(); ++i) {
        const std::int64_t ix = cell(s.x[i], g.def.xmn, g.def.xsiz, g.nx);
        const std::int64_t iy = cell(s.y[i], g.def.ymn, g.def.ysiz, g.ny);
        const std::int64_t iz = g.nz == 1 ? 0 : cell(s.z[i], g.def.zmn, g.def.zsiz, g.nz);
        if (ix < 0 || iy < 0 || iz < 0) {
            a.free_data.push_back(i);
            continue;
        }
        const std::int64_t node = g.def.index(ix, iy, iz);
        const double dx = (s.x[i] - g.xc(ix)) / g.def.xsiz, dy = (s.y[i] - g.yc(iy)) / g.def.ysiz;
        const double dz = g.nz == 1 ? 0.0 : (s.z[i] - g.zc(iz)) / g.def.zsiz;
        const double d2 = dx * dx + dy * dy + dz * dz;
        auto& cur = a.node_datum[static_cast<std::size_t>(node)];
        if (cur < 0) {
            cur = static_cast<std::int64_t>(i);
            best[static_cast<std::size_t>(node)] = d2;
        } else {
            ++a.dropped;
            if (d2 < best[static_cast<std::size_t>(node)]) {   // strictly closer wins; ties keep the first
                cur = static_cast<std::int64_t>(i);
                best[static_cast<std::size_t>(node)] = d2;
            }
        }
    }
    return a;
}

Result<NodeTemplate> build_template(const NodeGrid& g, const engines::SearchParams& sp, std::size_t cap) {
    // The search metric of NeighborSearch (no data needed).
    const std::vector<double> none;
    auto metric = NeighborSearch::create(none, none, none, sp);
    if (!metric) return metric.error();
    const bool unlimited = metric->unlimited();
    const double rad2 = sp.radii[0] * sp.radii[0];
    const auto r = setrot_rotation(sp.angles[0], sp.angles[1], sp.angles[2]);
    const double siz[3] = {g.def.xsiz, g.def.ysiz, g.def.zsiz};
    const std::int64_t nn[3] = {g.nx, g.ny, g.nz};
    std::array<std::int64_t, 3> half{};
    for (std::size_t a = 0; a < 3; ++a) {
        double e = 0.0;
        if (!unlimited) {
            double e2 = 0.0;
            for (std::size_t k = 0; k < 3; ++k) {
                const double rk = std::min(sp.radii[k], 1e15);
                e2 += (rk * r[k][a]) * (rk * r[k][a]);
            }
            e = std::sqrt(e2) / siz[a];
        } else {
            e = 1e15;
        }
        // Same relative tolerance as the d2 test below, so nodes on the radius stay in (N-63).
        half[a] = std::min<std::int64_t>(nn[a] - 1, static_cast<std::int64_t>(std::min(e * (1.0 + 1e-12), 1e15)));
    }
    // Keep the enumerated box to a few times the cap (shrinking every axis alike).
    const double box = static_cast<double>(2 * half[0] + 1) * static_cast<double>(2 * half[1] + 1) *
                       static_cast<double>(2 * half[2] + 1);
    NodeTemplate t;
    const double limit = 4.0 * static_cast<double>(std::max<std::size_t>(cap, 1));
    if (box > limit) {
        int dims = 0;
        for (std::size_t a = 0; a < 3; ++a)
            if (half[a] > 0) ++dims;
        const double f = std::pow(limit / box, 1.0 / std::max(dims, 1));
        for (std::size_t a = 0; a < 3; ++a) half[a] = std::max<std::int64_t>(half[a] > 0 ? 1 : 0, static_cast<std::int64_t>(static_cast<double>(half[a]) * f));
        t.truncated = true;
    }
    struct Item {
        double d2;
        std::array<std::int32_t, 3> o;
    };
    std::vector<Item> items;
    for (std::int64_t k = -half[2]; k <= half[2]; ++k)
        for (std::int64_t j = -half[1]; j <= half[1]; ++j)
            for (std::int64_t i = -half[0]; i <= half[0]; ++i) {
                if (i == 0 && j == 0 && k == 0) continue;
                const double dx = static_cast<double>(i) * siz[0], dy = static_cast<double>(j) * siz[1],
                             dz = static_cast<double>(k) * siz[2];
                const double d2 = metric->sqdist(dx, dy, dz);
                if (!unlimited && d2 > rad2 * (1.0 + 1e-12)) continue;
                items.push_back({d2, {static_cast<std::int32_t>(i), static_cast<std::int32_t>(j),
                                      static_cast<std::int32_t>(k)}});
            }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.d2 != b.d2) return a.d2 < b.d2;
        return a.o < b.o;   // fixed tie order
    });
    if (items.size() > cap) {
        items.resize(cap);
        t.truncated = true;
    }
    t.off.reserve(items.size());
    for (const auto& it : items) t.off.push_back(it.o);
    return t;
}

std::vector<std::vector<std::int64_t>> path_levels(const NodeGrid& g, const Assignment& a, int levels) {
    levels = std::clamp(levels, 0, 20);
    std::vector<std::vector<std::int64_t>> out(static_cast<std::size_t>(levels) + 1);
    for (std::int64_t node = 0; node < g.n; ++node) {
        if (a.node_datum[static_cast<std::size_t>(node)] >= 0) continue;
        std::int64_t ix, iy, iz;
        g.coords(node, ix, iy, iz);
        int lev = 0;
        for (int L = levels; L >= 1; --L) {
            const std::int64_t s = std::int64_t{1} << L;
            const bool on = ix % s == 0 && iy % s == 0 && (g.nz == 1 || iz % s == 0);
            if (on) {
                lev = L;
                break;
            }
        }
        out[static_cast<std::size_t>(levels - lev)].push_back(node);   // coarse level first
    }
    return out;
}

void draw_path(const std::vector<std::vector<std::int64_t>>& levels, Rng& rng, std::vector<std::int64_t>& path) {
    path.clear();
    for (const auto& lv : levels) {
        const std::size_t b = path.size();
        path.insert(path.end(), lv.begin(), lv.end());
        if (path.size() - b < 2) continue;   // empty or single-node level: nothing to shuffle (N-1)
        // Fisher–Yates on [b, end).
        for (std::size_t i = path.size() - 1; i > b; --i) {
            const std::size_t j = b + static_cast<std::size_t>(rng.below(i - b + 1));
            std::swap(path[i], path[j]);
        }
    }
}

// ---- neighbourhood -----------------------------------------------------------------------------------------

void Neighbourhood::gather(std::int64_t node, const std::vector<char>& known, std::vector<Neigh>& out,
                           NeighborSearch::Scratch& scratch, std::vector<Neighbor>& tmp) const {
    out.clear();
    std::int64_t ix, iy, iz;
    g_.coords(node, ix, iy, iz);
    const double x0 = g_.xc(ix), y0 = g_.yc(iy), z0 = g_.zc(iz);
    // Free data (not on nodes): the ellipsoid search with octants.
    if (search_ && search_->size() > 0) {
        search_->find(x0, y0, z0, tmp, scratch);
        for (const auto& nb : tmp) {
            const std::size_t d = free_index_[nb.index];
            out.push_back({s_.x[d], s_.y[d], s_.z[d], static_cast<std::int64_t>(d), -1, nb.sqdist});
        }
    }
    const std::size_t nfree = out.size();
    // Nodes through the template: assigned data (max_data) and simulated nodes (max_nodes).
    // N-31: free and assigned data share one max_data budget (they used to get one each).
    int ndat = static_cast<int>(nfree), nsim = 0;
    const int maxd = c_.max_data, maxn = c_.max_nodes;
    const auto node_d2 = [&](double xn, double yn, double zn) {
        return search_ ? search_->sqdist(xn - x0, yn - y0, zn - z0)
                       : (xn - x0) * (xn - x0) + (yn - y0) * (yn - y0) + (zn - z0) * (zn - z0);
    };
    for (const auto& o : t_.off) {
        if (ndat >= maxd && nsim >= maxn) break;
        const std::int64_t jx = ix + o[0], jy = iy + o[1], jz = iz + o[2];
        if (jx < 0 || jy < 0 || jz < 0 || jx >= g_.nx || jy >= g_.ny || jz >= g_.nz) continue;
        const std::int64_t m = g_.def.index(jx, jy, jz);
        if (!known[static_cast<std::size_t>(m)]) continue;
        const std::int64_t d = a_.node_datum[static_cast<std::size_t>(m)];
        if (d >= 0) {
            if (ndat >= maxd) continue;
            ++ndat;
            out.push_back({g_.xc(jx), g_.yc(jy), g_.zc(jz), d, m, node_d2(g_.xc(jx), g_.yc(jy), g_.zc(jz))});
        } else {
            if (nsim >= maxn) continue;
            // A simulated node at the location of a free datum duplicates it.
            bool dup = false;
            const double xn = g_.xc(jx), yn = g_.yc(jy), zn = g_.zc(jz);
            for (std::size_t q = 0; q < nfree; ++q) {
                if (std::abs(out[q].x - xn) + std::abs(out[q].y - yn) + std::abs(out[q].z - zn) <=
                    1e-9 * (g_.def.xsiz + g_.def.ysiz + g_.def.zsiz)) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            ++nsim;
            out.push_back({xn, yn, zn, -1, m, node_d2(xn, yn, zn)});
        }
    }
    // Distance order (stable: ties keep free data, then template order), so the
    // singular-system retry's pop_back() really drops the farthest neighbour (N-31).
    std::stable_sort(out.begin(), out.end(), [](const Neigh& a, const Neigh& b) { return a.d2 < b.d2; });
}

// ---- kriging ---------------------------------------------------------------------------------------------------

bool krige(const CovarianceModel& cov, const std::vector<Neigh>& nb, double x0, double y0, double z0, bool ordinary,
           KrigeWork& wk, double& variance) {
    const Eigen::Index n = static_cast<Eigen::Index>(nb.size());
    const Eigen::Index m = ordinary ? n + 1 : n;
    wk.a.resize(m, m);
    wk.r.resize(m);
    for (Eigen::Index i = 0; i < n; ++i) {
        const auto& p = nb[static_cast<std::size_t>(i)];
        wk.a(i, i) = cov.c0();
        for (Eigen::Index j = 0; j < i; ++j) {
            const auto& q = nb[static_cast<std::size_t>(j)];
            const double c = cov.cov(p.x - q.x, p.y - q.y, p.z - q.z);
            wk.a(i, j) = c;
            wk.a(j, i) = c;
        }
        wk.r(i) = cov.cov(p.x - x0, p.y - y0, p.z - z0);
    }
    if (ordinary) {
        for (Eigen::Index i = 0; i < n; ++i) {
            wk.a(i, n) = 1.0;
            wk.a(n, i) = 1.0;
        }
        wk.a(n, n) = 0.0;
        wk.r(n) = 1.0;
    }
    bool ok = false;
    if (!ordinary) {
        Eigen::LLT<Eigen::MatrixXd> llt(wk.a);
        if (llt.info() == Eigen::Success) {
            wk.w = llt.solve(wk.r);
            ok = wk.w.allFinite();
        }
    }
    if (!ok) {
        Eigen::PartialPivLU<Eigen::MatrixXd> lu(wk.a);
        wk.w = lu.solve(wk.r);
        // Residual check per row scale (N-30): covariance rows are of order C(0), the
        // unbiasedness row of order 1. An absolute floor of 1e-6 accepted singular
        // systems whenever C(0) << 1e-6 (raw-unit variables).
        if (wk.w.allFinite()) {
            const Eigen::VectorXd res = (wk.a * wk.w - wk.r).cwiseAbs();
            const double c0 = cov.c0() > 0.0 ? cov.c0() : 1.0;
            ok = res.head(n).size() == 0 || res.head(n).maxCoeff() <= 1e-6 * c0;
            if (ordinary) ok = ok && res(n) <= 1e-6 * std::max(1.0, wk.w.head(n).cwiseAbs().sum());
        }
    }
    if (!ok) return false;
    double v = cov.c0();
    for (Eigen::Index i = 0; i < n; ++i) v -= wk.w(i) * wk.r(i);
    if (ordinary) v -= wk.w(n);
    variance = v;
    return true;
}

// ---- realization driver -------------------------------------------------------------------------------------------

Result<void> run_realizations(std::int64_t nreal, JobContext& ctx, std::string_view stage,
                              const RealizationBody& body) {
    std::size_t workers = ctx.max_threads();
    if (workers == 0) workers = std::max(1u, std::thread::hardware_concurrency());
    workers = std::max<std::size_t>(1, std::min<std::size_t>(workers, static_cast<std::size_t>(nreal)));
    std::atomic<std::int64_t> next{0}, done{0};
    std::atomic<bool> failed{false};
    std::mutex err_mutex;
    std::optional<Error> first_error;
    std::int64_t first_error_real = std::numeric_limits<std::int64_t>::max();
    std::exception_ptr exc;

    auto loop = [&](std::size_t w) {
        const bool reporter = w == 0;
        try {
            for (;;) {
                if (failed.load(std::memory_order_relaxed) || ctx.is_cancelled()) return;
                const std::int64_t r = next.fetch_add(1, std::memory_order_relaxed);
                if (r >= nreal) return;
                const std::function<void(double)> progress = [&](double f) {
                    if (!reporter) return;
                    const double d = static_cast<double>(done.load(std::memory_order_relaxed));
                    ctx.report_progress(std::min(1.0, (d + std::clamp(f, 0.0, 1.0)) / static_cast<double>(nreal)),
                                        stage);
                };
                auto res = body(r, w, progress);
                if (!res) {
                    std::lock_guard lock(err_mutex);
                    if (r < first_error_real) {
                        first_error_real = r;
                        first_error = res.error();
                    }
                    failed.store(true);
                    return;
                }
                const auto d = done.fetch_add(1) + 1;
                if (reporter) ctx.report_progress(static_cast<double>(d) / static_cast<double>(nreal), stage);
            }
        } catch (...) {
            std::lock_guard lock(err_mutex);
            if (!exc) exc = std::current_exception();
            failed.store(true);
        }
    };
    {
        std::vector<std::jthread> pool;
        for (std::size_t w = 1; w < workers; ++w) pool.emplace_back(loop, w);
        loop(0);
    }
    if (exc) {
        try {
            std::rethrow_exception(exc);
        } catch (const std::bad_alloc&) {
            return gs::core::make_error(ErrorCode::OutOfMemory, "out of memory during simulation");
        } catch (const std::exception& ex) {
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.internal", ex.what());
        } catch (...) {
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.internal", "unknown error during simulation");
        }
    }
    if (ctx.is_cancelled()) return gs::core::make_error(ErrorCode::Cancelled, "cancelled");
    if (first_error) return *first_error;
    ctx.report_progress(1.0, stage);
    return {};
}

}  // namespace gw::estim::sim
