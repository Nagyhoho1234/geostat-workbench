// native.krige3d — 3D simple / ordinary / universal / external-drift kriging
// of points and blocks, and leave-one-out cross-validation (see krige3d.hpp).
// Written from the method (GSLIB kt3d documentation, Deutsch & Journel 1998,
// §IV); no Fortran is translated.
#include "gw/estim/krige3d.hpp"

#include "gw/estim/covariance.hpp"
#include "gw/estim/search.hpp"
#include "parallel.hpp"

#include <Eigen/Cholesky>
#include <Eigen/Core>
#include <Eigen/LU>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace gw::estim {

namespace {

using engines::KrigeParams;
using Type = KrigeParams::Type;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// ---- inputs -------------------------------------------------------------------------------

struct DriftGrid {
    const Grid* grid = nullptr;
    const std::vector<double>* band = nullptr;

    [[nodiscard]] bool valid() const noexcept { return band != nullptr; }
    // Value of the cell containing (x, y, z); a single-layer grid ignores z.
    [[nodiscard]] double at(double x, double y, double z) const noexcept {
        const GridDef& d = grid->def;
        const auto idx = [](double c, double mn, double siz, std::int64_t n) -> std::int64_t {
            const double f = std::floor((c - (mn - 0.5 * siz)) / siz);
            if (!(f >= 0.0) || f >= static_cast<double>(n)) {
                // Points exactly on the upper edge belong to the last cell.
                if (f == static_cast<double>(n) && std::abs(c - (mn + (static_cast<double>(n) - 0.5) * siz)) <=
                                                       1e-9 * std::max(1.0, std::abs(siz)))
                    return n - 1;
                return -1;
            }
            return static_cast<std::int64_t>(f);
        };
        const std::int64_t ix = idx(x, d.xmn, d.xsiz, d.nx), iy = idx(y, d.ymn, d.ysiz, d.ny);
        const std::int64_t iz = d.nz == 1 ? 0 : idx(z, d.zmn, d.zsiz, d.nz);
        if (ix < 0 || iy < 0 || iz < 0) return kNaN;
        return (*band)[static_cast<std::size_t>(d.index(ix, iy, iz))];
    }
};

Result<DriftGrid> drift_grid_of(const KrigeParams& p) {
    DriftGrid g;
    if (!p.drift_grid) return g;
    g.grid = p.drift_grid.get();
    g.band = g.grid->band("drift");
    if (!g.band && !g.grid->bands.empty()) g.band = &g.grid->bands.front();
    if (!g.band || g.band->size() != static_cast<std::size_t>(g.grid->def.cell_count()))
        return make_gw_error(ErrorCode::InvalidArgument, kMissingDrift, "drift grid has no usable band");
    return g;
}

[[nodiscard]] bool needs_secondary(Type t) noexcept {
    return t == Type::ExternalDrift || t == Type::NonStationarySimple;
}

struct Samples {
    std::vector<double> x, y, z, v, sec;   // sec: external drift / local mean (if needed)
    std::vector<std::size_t> rows;
    double extent = 0.0;                   // bounding-box diagonal
};

Result<Samples> extract(const Dataset& data, const KrigeParams& p, const DriftGrid& dg) {
    const auto col_of = [&](ColumnRole r) -> const Column* {
        const auto it = data.roles.find(r);
        if (it == data.roles.end() || it->second.empty()) return nullptr;
        const std::size_t i = it->second.front();
        return i < data.columns.size() ? &data.columns[i] : nullptr;
    };
    const Column* cx = col_of(ColumnRole::X);
    const Column* cy = col_of(ColumnRole::Y);
    const Column* cz = col_of(ColumnRole::Z);
    const Column* cv = data.column(p.variable);
    if (!cx || !cy) return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "dataset has no X/Y columns");
    if (!cv)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "no column named '" + p.variable + "'");
    const Column* cs = nullptr;
    const bool sec = needs_secondary(p.type);
    if (sec) {
        if (p.external_drift_variable) {
            cs = data.column(*p.external_drift_variable);
            if (!cs)
                return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn,
                                     "no column named '" + *p.external_drift_variable + "'");
        } else if (!dg.valid()) {
            return make_gw_error(ErrorCode::InvalidArgument, kMissingDrift,
                                 "external drift / local mean needs a data column or a drift grid");
        }
    }
    std::size_t n = std::min(cx->values.size(), std::min(cy->values.size(), cv->values.size()));
    if (cz) n = std::min(n, cz->values.size());
    if (cs) n = std::min(n, cs->values.size());
    Samples s;
    std::array<double, 3> lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
                             std::numeric_limits<double>::max()};
    std::array<double, 3> hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(),
                             std::numeric_limits<double>::lowest()};
    for (std::size_t i = 0; i < n; ++i) {
        const double x = cx->values[i], y = cy->values[i], z = cz ? cz->values[i] : 0.0, v = cv->values[i];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(v)) continue;
        if (v < p.tmin || v >= p.tmax) continue;
        double e = 0.0;
        if (sec) {
            e = cs ? cs->values[i] : dg.at(x, y, z);
            if (!std::isfinite(e)) continue;
        }
        s.x.push_back(x);
        s.y.push_back(y);
        s.z.push_back(z);
        s.v.push_back(v);
        if (sec) s.sec.push_back(e);
        s.rows.push_back(i);
        const double c[3] = {x, y, z};
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], c[a]);
            hi[a] = std::max(hi[a], c[a]);
        }
    }
    if (s.v.empty()) return make_gw_error(ErrorCode::InvalidArgument, kNoData, "no valid samples after trimming");
    double e2 = 0.0;
    for (int a = 0; a < 3; ++a) e2 += (hi[a] - lo[a]) * (hi[a] - lo[a]);
    s.extent = std::sqrt(e2);
    return s;
}

// ---- the kriging engine -------------------------------------------------------------------

struct Offsets {
    std::vector<std::array<double, 3>> p;   // discretisation offsets from the node
    [[nodiscard]] bool point() const noexcept { return p.size() <= 1; }
};

// kt3d discretisation: nxdis·nydis·nzdis points centred in the cell, x outer, z inner.
Offsets block_offsets(const std::array<int, 3>& nd, const GridDef& def) {
    Offsets o;
    const int nx = std::max(1, nd[0]), ny = std::max(1, nd[1]), nz = std::max(1, nd[2]);
    if (nx * ny * nz == 1) {
        o.p.push_back({0.0, 0.0, 0.0});
        return o;
    }
    const double dx = def.xsiz / nx, dy = def.ysiz / ny, dz = def.zsiz / nz;
    for (int i = 0; i < nx; ++i)
        for (int j = 0; j < ny; ++j)
            for (int k = 0; k < nz; ++k)
                o.p.push_back({-0.5 * def.xsiz + (i + 0.5) * dx, -0.5 * def.ysiz + (j + 0.5) * dy,
                               -0.5 * def.zsiz + (k + 0.5) * dz});
    return o;
}

struct NodeResult {
    double est = kNaN, var = kNaN;
};

class Engine {
public:
    struct Scratch {
        NeighborSearch::Scratch search;
        std::vector<Neighbor> nb;
        Eigen::MatrixXd a;
        Eigen::VectorXd rhs, sol;
        Eigen::PartialPivLU<Eigen::MatrixXd> lu;
        Eigen::LLT<Eigen::MatrixXd> llt;
    };

    Engine(const Samples& s, CovarianceModel cov, const KrigeParams& p, Offsets off, NeighborSearch search)
        : s_(s), cov_(std::move(cov)), p_(p), off_(std::move(off)), search_(std::move(search)) {
        zero_tol2_ = std::pow(1e-10 * std::max(s.extent, 1e-300), 2);
        // Drift terms (the constant first).
        if (p.type == Type::Ordinary || p.type == Type::UniversalDrift || p.type == Type::ExternalDrift) {
            constant_ = true;
            if (p.type != Type::Ordinary)
                for (int t = 0; t < 9; ++t)
                    if (p.drift_terms[static_cast<std::size_t>(t)]) monomials_.push_back(t);
            external_ = p.type == Type::ExternalDrift;
        }
        ndrift_ = (constant_ ? 1 : 0) + static_cast<int>(monomials_.size()) + (external_ ? 1 : 0);
        simple_ = p.type == Type::Simple || p.type == Type::NonStationarySimple;
        // Target-to-target covariance.
        const double c0 = cov_.c0();
        if (off_.point()) {
            cbb_ = c0 - cov_.nugget_error();
        } else {
            double acc = 0.0;
            for (std::size_t i = 0; i < off_.p.size(); ++i)
                for (std::size_t j = 0; j < off_.p.size(); ++j) {
                    if (i == j) {
                        acc += c0 - cov_.nugget();
                    } else {
                        const auto& a = off_.p[i];
                        const auto& b = off_.p[j];
                        acc += cov_.cov(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
                    }
                }
            cbb_ = acc / static_cast<double>(off_.p.size() * off_.p.size());
        }
        // Mean of each monomial over the discretisation offsets (unscaled).
        for (int t : monomials_) {
            double m = 0.0;
            for (const auto& o : off_.p) m += monomial(t, o[0], o[1], o[2]);
            monomial_mean_raw_.push_back(m / static_cast<double>(off_.p.size()));
        }
    }

    [[nodiscard]] int drift_count() const noexcept { return ndrift_; }
    [[nodiscard]] bool point() const noexcept { return off_.point(); }

    // Kriging at (x0, y0, z0). target_sec: external drift value / local mean
    // at the target (ExternalDrift, NonStationarySimple). exclude_tol >= 0
    // leaves out data within that L1 distance (cross-validation).
    NodeResult solve(double x0, double y0, double z0, double target_sec, Scratch& sc, double exclude_tol) const {
        NodeResult r;
        if (needs_secondary(p_.type) && !std::isfinite(target_sec)) return r;
        const std::size_t n = search_.find(x0, y0, z0, sc.nb, sc.search, exclude_tol);
        if (static_cast<int>(n) < p_.search.min_data) return r;
        const double mean = p_.type == Type::Simple ? p_.simple_mean : target_sec;
        if (n == 0) {
            if (simple_) {
                r.est = mean;
                r.var = cbb_;
            }
            return r;
        }
        if (ndrift_ > 0 && static_cast<int>(n) <= ndrift_) return r;

        const auto neq = static_cast<Eigen::Index>(n) + ndrift_;
        const auto ni = static_cast<Eigen::Index>(n);
        sc.a.resize(neq, neq);
        sc.rhs.resize(neq);
        const double c0 = cov_.c0();
        const auto& nb = sc.nb;
        for (Eigen::Index i = 0; i < ni; ++i) {
            const std::size_t di = nb[static_cast<std::size_t>(i)].index;
            sc.a(i, i) = c0;
            for (Eigen::Index j = i + 1; j < ni; ++j) {
                const std::size_t dj = nb[static_cast<std::size_t>(j)].index;
                const double c = cov_.cov(s_.x[di] - s_.x[dj], s_.y[di] - s_.y[dj], s_.z[di] - s_.z[dj]);
                sc.a(i, j) = c;
                sc.a(j, i) = c;
            }
            sc.rhs(i) = rhs_cov(s_.x[di] - x0, s_.y[di] - y0, s_.z[di] - z0);
        }
        if (ndrift_ > 0) {
            // Drift columns, scaled to the covariance magnitude for conditioning
            // (the scaling does not change the solution's estimate or variance).
            const double scale = c0 > 0.0 ? c0 : 1.0;
            double len = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t d = nb[i].index;
                len = std::max({len, std::abs(s_.x[d] - x0), std::abs(s_.y[d] - y0), std::abs(s_.z[d] - z0)});
            }
            if (!(len > 0.0)) len = 1.0;
            double ext_scale = 0.0;
            if (external_) {
                for (std::size_t i = 0; i < n; ++i)
                    ext_scale = std::max(ext_scale, std::abs(s_.sec[nb[i].index] - target_sec));
                if (!(ext_scale > 0.0)) ext_scale = 1.0;
            }
            for (Eigen::Index k = ni; k < neq; ++k)
                for (Eigen::Index l = ni; l < neq; ++l) sc.a(k, l) = 0.0;
            Eigen::Index col = ni;
            if (constant_) {
                for (Eigen::Index i = 0; i < ni; ++i) sc.a(i, col) = sc.a(col, i) = scale;
                sc.rhs(col) = scale;
                ++col;
            }
            for (std::size_t t = 0; t < monomials_.size(); ++t, ++col) {
                for (Eigen::Index i = 0; i < ni; ++i) {
                    const std::size_t d = nb[static_cast<std::size_t>(i)].index;
                    const double f = monomial(monomials_[t], (s_.x[d] - x0) / len, (s_.y[d] - y0) / len,
                                              (s_.z[d] - z0) / len) *
                                     scale;
                    sc.a(i, col) = sc.a(col, i) = f;
                }
                const int deg = monomials_[t] < 3 ? 1 : 2;
                sc.rhs(col) = monomial_mean_raw_[t] / (deg == 1 ? len : len * len) * scale;
            }
            if (external_) {
                for (Eigen::Index i = 0; i < ni; ++i) {
                    const double f = (s_.sec[nb[static_cast<std::size_t>(i)].index] - target_sec) / ext_scale * scale;
                    sc.a(i, col) = sc.a(col, i) = f;
                }
                sc.rhs(col) = 0.0;
                ++col;
            }
        }

        if (ndrift_ == 0) {
            sc.llt.compute(sc.a);
            if (sc.llt.info() != Eigen::Success) return r;
            sc.sol = sc.llt.solve(sc.rhs);
        } else {
            sc.lu.compute(sc.a);
            if (!(sc.lu.rcond() > 1e-13)) return r;
            sc.sol = sc.lu.solve(sc.rhs);
        }
        double est = 0.0;
        for (Eigen::Index i = 0; i < ni; ++i) {
            const std::size_t d = nb[static_cast<std::size_t>(i)].index;
            const double z = p_.type == Type::Simple                ? s_.v[d] - mean
                             : p_.type == Type::NonStationarySimple ? s_.v[d] - s_.sec[d]
                                                                    : s_.v[d];
            est += sc.sol(i) * z;
        }
        if (simple_) est += mean;
        double var = cbb_;
        for (Eigen::Index k = 0; k < neq; ++k) var -= sc.sol(k) * sc.rhs(k);
        if (!std::isfinite(est) || !std::isfinite(var)) return r;
        r.est = est;
        r.var = var;
        return r;
    }

private:
    // x y z xx yy zz xy xz yz
    static double monomial(int t, double x, double y, double z) noexcept {
        switch (t) {
            case 0: return x;
            case 1: return y;
            case 2: return z;
            case 3: return x * x;
            case 4: return y * y;
            case 5: return z * z;
            case 6: return x * y;
            case 7: return x * z;
            default: return y * z;
        }
    }

    [[nodiscard]] bool coincident(double dx, double dy, double dz) const noexcept {
        return dx * dx + dy * dy + dz * dz <= zero_tol2_;
    }

    // Covariance between a datum at separation (dx, dy, dz) from the node and
    // the (noise-free) point or block target.
    [[nodiscard]] double rhs_cov(double dx, double dy, double dz) const noexcept {
        const double c0 = cov_.c0();
        if (off_.point()) {
            if (coincident(dx, dy, dz)) return c0 - cov_.nugget_error();
            return cov_.cov(dx, dy, dz);
        }
        double acc = 0.0;
        for (const auto& o : off_.p) {
            const double ex = dx - o[0], ey = dy - o[1], ez = dz - o[2];
            acc += coincident(ex, ey, ez) ? c0 - cov_.nugget() : cov_.cov(ex, ey, ez);
        }
        return acc / static_cast<double>(off_.p.size());
    }

    const Samples& s_;
    CovarianceModel cov_;
    const KrigeParams& p_;
    Offsets off_;
    NeighborSearch search_;
    double zero_tol2_ = 0.0;
    double cbb_ = 0.0;
    bool constant_ = false, external_ = false, simple_ = false;
    std::vector<int> monomials_;
    std::vector<double> monomial_mean_raw_;
    int ndrift_ = 0;
};

// ---- shared setup -------------------------------------------------------------------------

struct Setup {
    Samples samples;
    DriftGrid drift;
    std::optional<Engine> engine;
};

Result<void> check_params(const KrigeParams& p) {
    const auto& bd = p.block_discretization;
    if (bd[0] < 1 || bd[1] < 1 || bd[2] < 1)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_parameter",
                             "block discretization must be >= 1 along each axis");
    if (static_cast<long long>(bd[0]) * bd[1] * bd[2] > 4096)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_parameter",
                             "too many block discretization points (> 4096)");
    if (p.search.min_data < 0 || p.search.max_data < 1)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_parameter",
                             "min_data must be >= 0 and max_data >= 1");
    return {};
}

// Engine keeps a reference to Setup::samples: Setup is heap-allocated and never moved.
Result<std::unique_ptr<Setup>> make_setup(const Dataset& data, const VariogramModel& model, const KrigeParams& p,
                                          Offsets off, double extent_hint, const Krige3DOptions& opt,
                                          const GridDef* superblock_grid, std::vector<std::string>& notes) {
    if (auto c = check_params(p); !c) return c.error();
    auto holder = std::make_unique<Setup>();
    Setup& st = *holder;
    auto dg = drift_grid_of(p);
    if (!dg) return dg.error();
    st.drift = *dg;
    auto smp = extract(data, p, st.drift);
    if (!smp) return smp.error();
    st.samples = std::move(*smp);
    const double extent = std::max(st.samples.extent, extent_hint);
    auto cov = CovarianceModel::create(model, extent > 0.0 ? extent : 1.0);
    if (!cov) return cov.error();
    if (!cov->bounded() && (p.type == Type::Simple || p.type == Type::NonStationarySimple))
        return make_gw_error(ErrorCode::InvalidArgument, kUnboundedSimple,
                             "simple kriging needs a bounded variogram model (no covariance otherwise)");
    auto search = NeighborSearch::create(st.samples.x, st.samples.y, st.samples.z, p.search, opt.tie_order,
                                         superblock_grid);
    if (!search) return search.error();

    if (p.type == Type::Ordinary && std::any_of(p.drift_terms.begin(), p.drift_terms.end(), [](bool b) { return b; }))
        notes.emplace_back("ordinary kriging: drift_terms ignored (use UniversalDrift for kriging with a trend)");
    if (!model.vertical_defined) {
        bool z_varies = false;
        for (double z : st.samples.z) z_varies = z_varies || z != st.samples.z.front();
        if (z_varies) notes.emplace_back("the variogram model has no vertical definition (2D source); "
                                         "vertical anisotropy uses its defaults");
    }
    st.engine.emplace(st.samples, std::move(*cov), p, std::move(off), std::move(*search));
    return holder;
}

double reported_variance(double var, const VariogramModel& m, const KrigeParams& p, bool point) noexcept {
    if (std::isnan(var)) return var;
    if (point && p.variance_includes_error_nugget) var += m.nugget_error;
    return var;
}

}  // namespace

// ---- public entry points ---------------------------------------------------------------------

Result<Grid> krige3d(const Dataset& data, const VariogramModel& model, const KrigeParams& p, const GridDef& def,
                     JobContext& ctx, const Krige3DOptions& opt, std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    if (auto v = def.validate(); !v) return v.error();
    if (needs_secondary(p.type) && !p.drift_grid)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingDrift,
                             "external drift / local mean needs a drift grid for the target nodes");
    const double grid_extent = std::sqrt(std::pow(static_cast<double>(def.nx) * def.xsiz, 2) +
                                         std::pow(static_cast<double>(def.ny) * def.ysiz, 2) +
                                         std::pow(static_cast<double>(def.nz) * def.zsiz, 2));
    auto st = make_setup(data, model, p, block_offsets(p.block_discretization, def), grid_extent, opt,
                         opt.superblock_grid ? &*opt.superblock_grid : &def, notes);
    if (!st) return st.error();
    const Engine& eng = *(*st)->engine;
    const bool point = eng.point();
    if (!point && model.nugget_error > 0.0 && p.variance_includes_error_nugget && p.output_variance)
        notes.emplace_back("block kriging: the error nugget is not added to the block variance "
                           "(convention under investigation, docs/decisions.md)");

    const auto ncell = static_cast<std::size_t>(def.cell_count());
    Grid out;
    out.def = def;
    std::vector<double> est(ncell, kNaN), var;
    if (p.output_variance) var.assign(ncell, kNaN);
    const bool sec = needs_secondary(p.type);
    const DriftGrid& dg = (*st)->drift;
    const bool same_def = dg.valid() && dg.grid->def == def;

    const std::size_t chunk = std::max<std::size_t>(1, opt.chunk_size);
    const std::size_t workers = detail::worker_count(ctx, (ncell + chunk - 1) / chunk);
    std::vector<Engine::Scratch> scratch(workers);
    auto ok = detail::parallel_chunks(ncell, chunk, workers, ctx, "kriging", [&](std::size_t b, std::size_t e,
                                                                                 std::size_t w) {
        for (std::size_t idx = b; idx < e; ++idx) {
            const auto i = static_cast<std::int64_t>(idx);
            const std::int64_t ix = i % def.nx, iy = (i / def.nx) % def.ny, iz = i / (def.nx * def.ny);
            const double x0 = def.xmn + static_cast<double>(ix) * def.xsiz;
            const double y0 = def.ymn + static_cast<double>(iy) * def.ysiz;
            const double z0 = def.zmn + static_cast<double>(iz) * def.zsiz;
            double ts = kNaN;
            if (sec) ts = same_def ? (*dg.band)[idx] : dg.at(x0, y0, z0);
            const NodeResult r = eng.solve(x0, y0, z0, ts, scratch[w], -1.0);
            est[idx] = r.est;
            if (p.output_variance) {
                const double v = reported_variance(r.var, model, p, point);
                var[idx] = p.report_stddev ? (std::isnan(v) ? v : std::sqrt(std::max(v, 0.0))) : v;
            }
        }
    });
    if (!ok) return ok.error();
    out.band_names.emplace_back("estimate");
    out.bands.push_back(std::move(est));
    if (p.output_variance) {
        out.band_names.emplace_back(p.report_stddev ? "stddev" : "variance");
        out.bands.push_back(std::move(var));
    }
    if (notes_out) *notes_out = std::move(notes);
    return out;
}

Result<CrossValidation> krige3d_cross_validate(const Dataset& data, const VariogramModel& model,
                                               const KrigeParams& p, JobContext& ctx, const Krige3DOptions& opt,
                                               std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    KrigeParams pp = p;
    if (pp.block_discretization != std::array<int, 3>{1, 1, 1}) {
        notes.emplace_back("cross-validation uses point kriging (block discretization ignored)");
        pp.block_discretization = {1, 1, 1};
    }
    // Targets are data points: the external drift / local mean comes from the
    // data column (or the drift grid sampled at the data).
    const bool sec = needs_secondary(pp.type);
    Offsets point;
    point.p.push_back({0.0, 0.0, 0.0});
    auto st = make_setup(data, model, pp, std::move(point), 0.0, opt,
                         opt.superblock_grid ? &*opt.superblock_grid : nullptr, notes);
    if (!st) return st.error();
    const Engine& eng = *(*st)->engine;
    const Samples& s = (*st)->samples;
    const double tol = opt.coincidence_tol >= 0.0 ? opt.coincidence_tol : 1e-9 * s.extent;

    const std::size_t n = s.v.size();
    CrossValidation cv;
    cv.rows = s.rows;
    cv.true_value = s.v;
    cv.estimate.assign(n, kNaN);
    cv.variance.assign(n, kNaN);
    const std::size_t chunk = std::max<std::size_t>(1, opt.chunk_size);
    const std::size_t workers = detail::worker_count(ctx, (n + chunk - 1) / chunk);
    std::vector<Engine::Scratch> scratch(workers);
    const auto body = [&](std::size_t b, std::size_t e, std::size_t w) {
        for (std::size_t i = b; i < e; ++i) {
            const double ts = sec ? s.sec[i] : kNaN;
            const NodeResult r = eng.solve(s.x[i], s.y[i], s.z[i], ts, scratch[w], tol);
            cv.estimate[i] = r.est;
            cv.variance[i] = reported_variance(r.var, model, pp, true);
        }
    };
    auto ok = detail::parallel_chunks(n, chunk, workers, ctx, "cross-validation", body);
    if (!ok) return ok.error();

    // Summary statistics over the estimated points (same definitions as gs.kriging2d).
    double se = 0.0, sse = 0.0, ssse = 0.0;
    std::size_t used = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(cv.estimate[i])) continue;
        const double err = cv.estimate[i] - cv.true_value[i];
        se += err;
        sse += err * err;
        if (cv.variance[i] > 0.0) ssse += err * err / cv.variance[i];
        ++used;
    }
    if (used > 0) {
        const double k = static_cast<double>(used);
        cv.mean_error = se / k;
        cv.mean_squared_error = sse / k;
        cv.mean_standardized_squared_error = ssse / k;
        double mt = 0.0, me = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            if (std::isfinite(cv.estimate[i])) {
                mt += cv.true_value[i];
                me += cv.estimate[i];
            }
        mt /= k;
        me /= k;
        double cte = 0.0, ctt = 0.0, cee = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            if (std::isfinite(cv.estimate[i])) {
                const double a = cv.true_value[i] - mt, b = cv.estimate[i] - me;
                cte += a * b;
                ctt += a * a;
                cee += b * b;
            }
        cv.correlation = (ctt > 0.0 && cee > 0.0) ? cte / std::sqrt(ctt * cee) : 0.0;
    }
    if (notes_out) *notes_out = std::move(notes);
    return cv;
}

Result<Grid> Krige3D::run(const Dataset& data, const VariogramModel& model, const KrigeParams& p, const GridDef& def,
                          JobContext& ctx) {
    notes_.clear();
    return krige3d(data, model, p, def, ctx, opt_, &notes_);
}

Result<CrossValidation> Krige3D::cross_validate(const Dataset& data, const VariogramModel& model,
                                                const KrigeParams& p, JobContext& ctx, const GridDef* grid) {
    notes_.clear();
    if (grid && !opt_.superblock_grid) {
        Krige3DOptions o = opt_;
        o.superblock_grid = *grid;
        return krige3d_cross_validate(data, model, p, ctx, o, &notes_);
    }
    return krige3d_cross_validate(data, model, p, ctx, opt_, &notes_);
}

std::unique_ptr<engines::IService> make_krige3d() { return std::make_unique<Krige3D>(); }

void register_estim_services(engines::ServiceRegistry& registry) {
    // add() only fails for a duplicate id, i.e. when registration runs twice.
    (void)registry.add({std::string(engines::ids::kKrige3D), engines::ServiceKind::Estimator,
                        "Kriging 3D (native)", false},
                       make_krige3d);
}

}  // namespace gw::estim
