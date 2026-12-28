// gw/estim/cokrige3d.hpp — native 3D cokriging (leftovers round, item 3).
#include "gw/estim/cokrige3d.hpp"

#include "gw/estim/krige3d.hpp"
#include "gw/model/number_text.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gw::estim {
namespace {

using engines::CokrigeInputs;
using engines::CokrigeParams;
using Type = CokrigeParams::Type;
using Mode = CokrigeParams::Mode;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Error bad(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kCokrigeModel, std::move(msg)); }
Error bad_input(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, std::move(msg)); }

// One covariance function C_ab(h) = C_ab(0) - γ_ab(h) of the cokriging model.
struct Cov {
    VariogramModel model;
    double c0 = 0.0;          // C_ab(0): nuggets + sills
    double nugget = 0.0;      // nugget_micro + nugget_error
    double nugget_error = 0.0;
    [[nodiscard]] double at(double dx, double dy, double dz) const noexcept { return c0 - model.gamma(dx, dy, dz); }
};
Cov make_cov(VariogramModel m) {
    Cov c;
    c.nugget = m.nugget_micro + m.nugget_error;
    c.nugget_error = m.nugget_error;
    c.c0 = c.nugget;
    for (const auto& s : m.structures) c.c0 += s.sill;
    c.model = std::move(m);
    return c;
}
VariogramModel scaled(VariogramModel m, double k) {
    m.nugget_micro *= k;
    m.nugget_error *= k;
    for (auto& s : m.structures) s.sill *= k;
    return m;
}

struct Model {
    std::size_t nvar = 0;                 // primary + secondaries (collocated: 2)
    std::vector<std::vector<Cov>> cov;    // nvar × nvar
    [[nodiscard]] const Cov& c(std::size_t a, std::size_t b) const { return cov[a][b]; }
};

// The LMC members in the request's variable order.
Result<Model> model_from_lmc(const CoregionalizationModel& lmc, const std::vector<std::string>& names,
                             std::vector<std::string>& notes) {
    if (auto v = lmc.validate(); !v) return v.error();
    const std::size_t n = names.size();
    if (lmc.size() != n)
        return bad("the coregionalization model has " + std::to_string(lmc.size()) + " variables, the request " +
                   std::to_string(n) + " (primary + secondaries)");
    std::vector<std::size_t> map(n);
    bool by_name = true;
    for (std::size_t i = 0; i < n; ++i) {
        auto it = std::find(lmc.variables.begin(), lmc.variables.end(), names[i]);
        if (it == lmc.variables.end()) {
            by_name = false;
            break;
        }
        map[i] = static_cast<std::size_t>(it - lmc.variables.begin());
    }
    if (!by_name) {
        for (std::size_t i = 0; i < n; ++i) map[i] = i;
        std::string list;
        for (std::size_t i = 0; i < n; ++i)
            list += (i ? ", " : "") + names[i] + " = " + lmc.variables[i];
        notes.push_back("coregionalization variables matched by position: " + list);
    }
    Model m;
    m.nvar = n;
    m.cov.assign(n, std::vector<Cov>(n));
    for (std::size_t a = 0; a < n; ++a)
        for (std::size_t b = 0; b < n; ++b) {
            const VariogramModel* vm = lmc.member(map[a], map[b]);
            if (!vm) return bad("coregionalization member missing");
            if (!vm->bounded()) return bad("cokriging needs bounded models (no power/linear/logarithmic structures)");
            m.cov[a][b] = make_cov(*vm);
        }
    return m;
}

// Markov model 1 (collocated): C_12 = ρ·sqrt(C22(0)/C11(0))·C_11, C_22(0) = secondary variance.
Result<Model> model_mm1(const VariogramModel& primary, double rho, double var2) {
    if (auto v = primary.validate(); !v) return v.error();
    if (!primary.bounded()) return bad("Markov model 1 needs a bounded primary model");
    if (!(std::abs(rho) <= 1.0)) return bad("Markov model 1: the correlation must be in [-1, 1]");
    if (!(var2 > 0.0) || !std::isfinite(var2)) return bad("Markov model 1: the secondary variance must be > 0");
    Model m;
    m.nvar = 2;
    m.cov.assign(2, std::vector<Cov>(2));
    m.cov[0][0] = make_cov(primary);
    const double c11 = m.cov[0][0].c0;
    if (!(c11 > 0.0)) return bad("Markov model 1: the primary sill must be > 0");
    const double k = rho * std::sqrt(var2 / c11);
    m.cov[0][1] = m.cov[1][0] = make_cov(scaled(primary, k));
    VariogramModel v2;
    v2.nugget_micro = var2;
    m.cov[1][1] = make_cov(v2);
    return m;
}

struct Data {
    std::vector<double> x, y, z;
    std::vector<std::vector<double>> v;   // per variable (full: primary + secondaries; collocated: primary)
};

double mean_of(const std::vector<double>& v) {
    double s = 0.0;
    std::size_t n = 0;
    for (double x : v)
        if (std::isfinite(x)) {
            s += x;
            ++n;
        }
    return n ? s / static_cast<double>(n) : kNaN;
}

}  // namespace

Result<Grid> cokrige3d(const CokrigeInputs& in, const CokrigeParams& p, const GridDef& def, JobContext& ctx,
                       const Cokrige3DOptions& opt, std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    if (!in.data) return bad_input("cokriging: no dataset");
    if (auto v = def.validate(); !v) return v.error();
    const Dataset& ds = *in.data;
    const bool coloc = p.mode == Mode::Collocated;
    if (coloc && p.type == Type::OrdinaryTraditional)
        return bad("collocated cokriging with traditional ordinary constraints has no solution (the single "
                   "secondary weight would be 0); use simple or standardized ordinary cokriging");
    if (!coloc && p.model == CokrigeParams::Model::MarkovModel1)
        return bad("Markov model 1 is for collocated cokriging; full cokriging needs a coregionalization model");
    if (!coloc && p.secondaries.empty()) return bad("full cokriging needs at least one secondary column");

    // ---- model ----
    std::vector<std::string> names{p.primary};
    if (!coloc) names.insert(names.end(), p.secondaries.begin(), p.secondaries.end());
    std::shared_ptr<const Grid> sgrid = in.secondary_grid;
    const std::vector<double>* sband = nullptr;
    if (coloc) {
        if (!sgrid) return bad_input("collocated cokriging needs a secondary grid");
        sband = sgrid->band("secondary");
        if (!sband && !sgrid->bands.empty()) sband = &sgrid->bands.front();
        if (!sband) return bad_input("the secondary grid has no band");
        const GridDef& g = sgrid->def;
        if (g.nx != def.nx || g.ny != def.ny || g.nz != def.nz ||
            std::abs(g.xmn - def.xmn) > 1e-9 * std::max(1.0, std::abs(def.xmn)) + 1e-6 * def.xsiz ||
            std::abs(g.ymn - def.ymn) > 1e-9 * std::max(1.0, std::abs(def.ymn)) + 1e-6 * def.ysiz ||
            std::abs(g.xsiz - def.xsiz) > 1e-6 * def.xsiz || std::abs(g.ysiz - def.ysiz) > 1e-6 * def.ysiz)
            return bad_input("the secondary grid must be on the target grid definition (collocated cokriging)");
        // The LMC variable of the grid: matched by the band name, else by position.
        names.push_back(sband == sgrid->band("secondary") || sgrid->band_names.empty() ? std::string("secondary")
                                                                                        : sgrid->band_names.front());
    }
    std::optional<Result<Model>> model;
    if (p.model == CokrigeParams::Model::Lmc) {
        if (!in.lmc) return bad("no coregionalization model");
        model = model_from_lmc(*in.lmc, names, notes);
    } else {
        if (!in.primary_model) return bad("Markov model 1 needs the primary variogram model");
        double var2 = p.secondary_variance;
        if (!(var2 > 0.0)) {
            double m = mean_of(*sband), s = 0.0;
            std::size_t n = 0;
            for (double x : *sband)
                if (std::isfinite(x)) {
                    s += (x - m) * (x - m);
                    ++n;
                }
            var2 = n ? s / static_cast<double>(n) : 0.0;
            notes.push_back("Markov model 1: secondary variance from the grid = " + text::format_number(var2, 6));
        }
        model = model_mm1(*in.primary_model, p.correlation, var2);
    }
    if (!*model) return model->error();
    const Model& M = **model;
    const std::size_t nvar = M.nvar;
    const std::size_t ndata_vars = coloc ? 1 : nvar;

    // ---- data ----
    const auto col_of = [&](ColumnRole r) -> const Column* {
        const auto it = ds.roles.find(r);
        if (it == ds.roles.end() || it->second.empty()) return nullptr;
        const std::size_t i = it->second.front();
        return i < ds.columns.size() ? &ds.columns[i] : nullptr;
    };
    const Column* cx = col_of(ColumnRole::X);
    const Column* cy = col_of(ColumnRole::Y);
    const Column* cz = col_of(ColumnRole::Z);
    if (!cx || !cy) return bad_input("dataset has no X/Y columns");
    std::vector<const Column*> cols;
    for (std::size_t k = 0; k < ndata_vars; ++k) {
        const Column* c = ds.column(names[k]);
        if (!c) return bad_input("no column named '" + names[k] + "'");
        cols.push_back(c);
    }
    const bool f32 = opt.gslib_compat;
    auto round = [f32](double v) { return f32 ? static_cast<double>(static_cast<float>(v)) : v; };
    Data d;
    d.v.resize(ndata_vars);
    const std::size_t nrows = std::min(cx->values.size(), cy->values.size());
    for (std::size_t i = 0; i < nrows; ++i) {
        const double x = cx->values[i], y = cy->values[i];
        const double z = cz && i < cz->values.size() ? cz->values[i] : def.zmn;   // GSLIB: no Z column = zmn
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
        bool any = false;
        std::vector<double> vals(ndata_vars, kNaN);
        for (std::size_t k = 0; k < ndata_vars; ++k) {
            const double v = i < cols[k]->values.size() ? cols[k]->values[i] : kNaN;
            if (std::isfinite(v) && v >= p.tmin && v < p.tmax) {
                vals[k] = round(v);
                any = true;
            }
        }
        if (!any && !f32) continue;   // cokb3d keeps every row as a location
        d.x.push_back(round(x));
        d.y.push_back(round(y));
        d.z.push_back(round(z));
        for (std::size_t k = 0; k < ndata_vars; ++k) d.v[k].push_back(vals[k]);
    }
    if (d.x.empty() || std::none_of(d.v[0].begin(), d.v[0].end(), [](double v) { return std::isfinite(v); }))
        return make_gw_error(ErrorCode::InvalidArgument, kNoData, "no valid primary data after trimming");

    // ---- means (Simple: estimate; standardized OK and Simple: shift of the secondaries) ----
    std::vector<double> means(nvar, kNaN);
    const bool shift = p.type != Type::OrdinaryTraditional;
    if (!p.means.empty()) {
        if (p.means.size() != nvar)
            return bad("give one mean per variable (" + std::to_string(nvar) + "), or none to use the data means");
        means = p.means;
    } else if (shift) {
        std::string list;
        for (std::size_t k = 0; k < nvar; ++k) {
            means[k] = (coloc && k == 1) ? mean_of(*sband) : mean_of(d.v[k]);
            list += (k ? ", " : "") + names[k] + " " + text::format_number(means[k], 6);
        }
        notes.push_back("means from the data (naive, not declustered): " + list);
    }

    // ---- search ----
    engines::SearchParams sp = p.search;
    sp.max_data = static_cast<int>(std::min<std::size_t>(d.x.size(), static_cast<std::size_t>(INT32_MAX)));
    sp.max_per_octant = 0;
    if (p.search.max_per_octant > 0) notes.push_back("max per octant is not used by cokriging (as cokb3d)");
    auto search = NeighborSearch::create(d.x, d.y, d.z, sp, f32 ? TieOrder::GslibKt3d : opt.tie_order, &def);
    if (!search) return search.error();
    const int maxp = std::max(p.search.max_data, 1);
    const int maxs = coloc ? 0 : std::max(p.max_secondary, 0);
    const int ndmin = std::max(p.search.min_data, 0);

    // ---- block discretisation (kt3d / cokb3d offsets) ----
    const int nxd = std::max(1, p.block_discretization[0]), nyd = std::max(1, p.block_discretization[1]),
              nzd = std::max(1, p.block_discretization[2]);
    std::vector<std::array<double, 3>> off;
    const bool point = nxd * nyd * nzd == 1;
    if (point) {
        off.push_back({0.0, 0.0, 0.0});
    } else {
        const double dx = def.xsiz / nxd, dy = def.ysiz / nyd, dz = def.zsiz / nzd;
        for (int i = 0; i < nxd; ++i)
            for (int j = 0; j < nyd; ++j)
                for (int k = 0; k < nzd; ++k)
                    off.push_back({-0.5 * def.xsiz + (i + 0.5) * dx, -0.5 * def.ysiz + (j + 0.5) * dy,
                                   -0.5 * def.zsiz + (k + 0.5) * dz});
    }
    constexpr double kEps = 1e-6;   // cokb3d EPSLON (squared distance of a coincident point)
    // C̄(datum of variable b, target block) for C_{1b}.
    auto rhs_cov = [&](std::size_t b, double dx, double dy, double dz) {
        const Cov& c = M.c(0, b);
        if (point) {
            const double v = c.at(dx, dy, dz);
            return (dx * dx + dy * dy + dz * dz) == 0.0 ? v - c.nugget_error : v;
        }
        double s = 0.0;
        for (const auto& o : off) {
            const double ex = dx - o[0], ey = dy - o[1], ez = dz - o[2];
            double v = c.at(ex, ey, ez);
            if (ex * ex + ey * ey + ez * ez < kEps) v -= c.nugget;
            s += v;
        }
        return s / static_cast<double>(off.size());
    };
    double cbb = 0.0;
    if (point) {
        cbb = M.c(0, 0).c0 - M.c(0, 0).nugget_error;
    } else {
        for (const auto& a : off)
            for (const auto& b : off)
                cbb += (&a == &b) ? M.c(0, 0).c0 - M.c(0, 0).nugget : M.c(0, 0).at(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
        cbb /= static_cast<double>(off.size() * off.size());
    }
    const double unbias = M.c(0, 0).c0;

    // ---- nodes ----
    Grid out;
    out.def = def;
    const std::int64_t ncell = def.cell_count();
    std::vector<double> est(static_cast<std::size_t>(ncell), kNaN), var(static_cast<std::size_t>(ncell), kNaN);
    NeighborSearch::Scratch scratch;
    std::vector<Neighbor> nb;
    struct Datum {
        double x, y, z, v;
        std::size_t var;
    };
    std::vector<Datum> sel;
    std::size_t n_few = 0, n_singular = 0, n_nosec = 0;
    std::int64_t cell = 0;
    for (std::int64_t iz = 0; iz < def.nz; ++iz)
        for (std::int64_t iy = 0; iy < def.ny; ++iy)
            for (std::int64_t ix = 0; ix < def.nx; ++ix, ++cell) {
                if ((cell & 255) == 0) {
                    if (ctx.is_cancelled()) return cancelled_error("cokriging");
                    ctx.report_progress(static_cast<double>(cell) / static_cast<double>(ncell), "cokriging");
                }
                const double x0 = round(def.xmn + static_cast<double>(ix) * def.xsiz);
                const double y0 = round(def.ymn + static_cast<double>(iy) * def.ysiz);
                const double z0 = round(def.zmn + static_cast<double>(iz) * def.zsiz);
                double sec0 = kNaN;
                if (coloc) {
                    sec0 = (*sband)[static_cast<std::size_t>(cell)];
                    if (!std::isfinite(sec0)) {
                        ++n_nosec;
                        continue;
                    }
                }
                search->find(x0, y0, z0, nb, scratch);
                sel.clear();
                int np = 0, ns = 0;
                for (const auto& n : nb) {
                    if (np >= maxp && ns >= maxs) break;
                    const std::size_t i = n.index;
                    if (np < maxp && std::isfinite(d.v[0][i])) {
                        sel.push_back({d.x[i], d.y[i], d.z[i], d.v[0][i], 0});
                        ++np;
                    }
                    for (std::size_t k = 1; k < ndata_vars; ++k)
                        if (ns < maxs && std::isfinite(d.v[k][i])) {
                            double v = d.v[k][i];
                            if (shift) v = round(v - means[k] + means[0]);
                            sel.push_back({d.x[i], d.y[i], d.z[i], v, k});
                            ++ns;
                        }
                }
                const std::size_t na = sel.size();
                const std::size_t ncon =
                    p.type == Type::Simple ? 0 : (p.type == Type::OrdinaryStandardized ? 1 : nvar);
                const std::size_t nextra = coloc ? 1 : 0;
                if (ncon > na || static_cast<int>(na) < ndmin || na == 0) {
                    ++n_few;
                    continue;
                }
                const std::size_t neq = na + nextra + ncon;
                Eigen::MatrixXd a = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(neq), static_cast<Eigen::Index>(neq));
                Eigen::VectorXd r = Eigen::VectorXd::Zero(static_cast<Eigen::Index>(neq));
                for (std::size_t j = 0; j < na; ++j) {
                    for (std::size_t i = 0; i <= j; ++i) {
                        const Cov& c = M.c(sel[i].var, sel[j].var);
                        const double v = c.at(sel[i].x - sel[j].x, sel[i].y - sel[j].y, sel[i].z - sel[j].z);
                        a(static_cast<Eigen::Index>(i), static_cast<Eigen::Index>(j)) = v;
                        a(static_cast<Eigen::Index>(j), static_cast<Eigen::Index>(i)) = v;
                    }
                    r(static_cast<Eigen::Index>(j)) =
                        rhs_cov(sel[j].var, sel[j].x - x0, sel[j].y - y0, sel[j].z - z0);
                }
                if (coloc) {
                    const auto e = static_cast<Eigen::Index>(na);
                    for (std::size_t i = 0; i < na; ++i) {
                        const auto ii = static_cast<Eigen::Index>(i);
                        a(e, ii) = a(ii, e) = rhs_cov(1, sel[i].x - x0, sel[i].y - y0, sel[i].z - z0);
                    }
                    a(e, e) = M.c(1, 1).c0;
                    r(e) = M.c(0, 1).c0 - (point ? M.c(0, 1).nugget_error : 0.0);
                }
                if (p.type == Type::OrdinaryStandardized) {
                    const auto l = static_cast<Eigen::Index>(na + nextra);
                    for (Eigen::Index i = 0; i < l; ++i) a(l, i) = a(i, l) = unbias;
                    r(l) = unbias;
                } else if (p.type == Type::OrdinaryTraditional) {
                    for (std::size_t k = 0; k < nvar; ++k) {
                        const auto l = static_cast<Eigen::Index>(na + k);
                        for (std::size_t i = 0; i < na; ++i)
                            if (sel[i].var == k) a(l, static_cast<Eigen::Index>(i)) = a(static_cast<Eigen::Index>(i), l) = unbias;
                    }
                    r(static_cast<Eigen::Index>(na)) = unbias;
                }
                Eigen::FullPivLU<Eigen::MatrixXd> lu(a);
                lu.setThreshold(1e-12);
                if (!lu.isInvertible()) {
                    ++n_singular;
                    continue;
                }
                const Eigen::VectorXd s = lu.solve(r);
                double sumw = 0.0, e = 0.0, v = cbb;
                for (std::size_t i = 0; i < na; ++i) {
                    const auto ii = static_cast<Eigen::Index>(i);
                    sumw += s(ii);
                    e += s(ii) * sel[i].v;
                    v -= s(ii) * r(ii);
                }
                if (coloc) {
                    const auto ee = static_cast<Eigen::Index>(na);
                    const double sv = round(sec0 - means[1] + means[0]);
                    e += s(ee) * (shift ? sv : sec0);
                    v -= s(ee) * r(ee);
                    sumw += s(ee);
                }
                for (std::size_t k = 0; k < ncon; ++k) {
                    const auto l = static_cast<Eigen::Index>(na + nextra + k);
                    if (opt.gslib_compat)
                        v -= s(l);   // cokb3d: the multipliers unscaled, every one of them
                    else
                        v -= s(l) * r(l);
                }
                if (p.type == Type::Simple) e += (1.0 - sumw) * means[0];
                est[static_cast<std::size_t>(cell)] = e;
                var[static_cast<std::size_t>(cell)] = v;
            }
    ctx.report_progress(1.0, "cokriging");

    if (n_few) notes.push_back(std::to_string(n_few) + " nodes unestimated: too few data in the search neighbourhood");
    if (n_singular) notes.push_back(std::to_string(n_singular) + " nodes unestimated: singular cokriging system");
    if (n_nosec) notes.push_back(std::to_string(n_nosec) + " nodes unestimated: no secondary value at the node");
    if (!point && M.c(0, 0).nugget_error > 0.0)
        notes.push_back("block cokriging variance excludes the error nugget");
    notes.push_back("one search ellipsoid for all variables (cokb3d searches with the primary radii only)");

    out.band_names = {"estimate"};
    out.bands = {std::move(est)};
    if (p.output_variance) {
        if (p.report_stddev) {
            for (double& x : var)
                if (std::isfinite(x)) x = std::sqrt(std::max(x, 0.0));
            out.band_names.push_back("stddev");
        } else {
            out.band_names.push_back("variance");
        }
        out.bands.push_back(std::move(var));
    }
    if (notes_out) *notes_out = std::move(notes);
    return out;
}

Result<Grid> Cokrige3D::run(const CokrigeInputs& in, const CokrigeParams& p, const GridDef& def, JobContext& ctx) {
    notes_.clear();
    return cokrige3d(in, p, def, ctx, opt_, &notes_);
}

std::unique_ptr<engines::IService> make_cokrige3d() { return std::make_unique<Cokrige3D>(); }

}  // namespace gw::estim
