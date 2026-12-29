// gw/estim/ik3d.hpp — native 3D indicator kriging (D46).
#include "gw/estim/ik3d.hpp"

#include "gw/estim/covariance.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/number_text.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace gw::estim {
namespace {

using engines::IndicatorKrigeInputs;
using engines::IndicatorKrigeParams;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Error bad_input(std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, std::move(msg)); }

}  // namespace

std::vector<double> correct_order_relations(const std::vector<double>& ccdf, std::size_t* changed, double* max_change) {
    const std::size_t n = ccdf.size();
    std::vector<double> up(n), down(n), out(n);
    for (std::size_t i = 0; i < n; ++i) up[i] = down[i] = std::clamp(ccdf[i], 0.0, 1.0);
    for (std::size_t i = 1; i < n; ++i) up[i] = std::max(up[i], up[i - 1]);
    for (std::size_t i = n; i-- > 1;) down[i - 1] = std::min(down[i - 1], down[i]);
    std::size_t moved = 0;
    double worst = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = 0.5 * (up[i] + down[i]);
        const double d = std::abs(out[i] - ccdf[i]);
        if (d > 0.0) {
            ++moved;
            worst = std::max(worst, d);
        }
    }
    if (changed) *changed = moved;
    if (max_change) *max_change = worst;
    return out;
}

Result<Grid> ik3d(const IndicatorKrigeInputs& in, const IndicatorKrigeParams& p, const GridDef& def, JobContext& ctx,
                  const Ik3DOptions& opt, std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    if (!in.data) return bad_input("indicator kriging: no dataset");
    if (!in.models) return make_gw_error(ErrorCode::InvalidArgument, engines::kBadIndicatorModels,
                                         "indicator kriging: no indicator model set");
    if (auto v = def.validate(); !v) return v.error();
    const IndicatorModelSet& set = *in.models;
    if (auto v = engines::validate_indicator_models(set); !v) return v.error();
    const Dataset& ds = *in.data;
    const std::size_t ncut = set.cutoffs.size();
    const bool median = set.median_ik;
    const bool f32 = opt.gslib_compat;
    auto round = [f32](double v) { return f32 ? static_cast<double>(static_cast<float>(v)) : v; };

    auto gcdf = engines::indicator_global_cdf(ds, set, p, &notes);
    if (!gcdf) return gcdf.error();
    std::vector<double> cut(ncut), F(ncut);
    for (std::size_t k = 0; k < ncut; ++k) {
        cut[k] = round(set.cutoffs[k]);
        F[k] = round((*gcdf)[k]);
    }

    // ---- covariance models ----
    std::vector<CovarianceModel> cov;
    for (std::size_t k = 0; k < (median ? 1 : ncut); ++k) {
        auto c = CovarianceModel::create(set.models[k]);
        if (!c) return c.error();
        cov.push_back(std::move(*c));
    }
    if (median) notes.push_back("median indicator kriging: one model, the same weights for every cutoff");

    // ---- data ----
    auto col_of = [&](ColumnRole r) -> const Column* {
        auto it = ds.roles.find(r);
        if (it == ds.roles.end() || it->second.empty()) return nullptr;
        const std::size_t i = it->second.front();
        return i < ds.columns.size() ? &ds.columns[i] : nullptr;
    };
    const Column* cx = col_of(ColumnRole::X);
    const Column* cy = col_of(ColumnRole::Y);
    const Column* cz = col_of(ColumnRole::Z);
    if (!cx || !cy) return bad_input("dataset has no X/Y columns");
    const Column* cv = ds.column(p.variable);
    if (!cv) return bad_input("no column named '" + p.variable + "'");
    std::vector<double> x, y, z;
    std::vector<std::vector<double>> ind(ncut);   // ind[k][datum]
    const std::size_t nrows = std::min({cx->values.size(), cy->values.size(), cv->values.size()});
    for (std::size_t i = 0; i < nrows; ++i) {
        const double xi = cx->values[i], yi = cy->values[i];
        const double zi = cz && i < cz->values.size() ? cz->values[i] : def.zmn;   // ik3d: no Z column = zmn
        const double v = cv->values[i];
        if (!std::isfinite(xi) || !std::isfinite(yi) || !std::isfinite(zi) || !std::isfinite(v)) continue;
        if (v < p.tmin || v >= p.tmax) continue;
        x.push_back(round(xi));
        y.push_back(round(yi));
        z.push_back(round(zi));
        const double vr = round(v);
        for (std::size_t k = 0; k < ncut; ++k) ind[k].push_back(indicator_code(vr, cut[k]));
    }
    if (x.empty()) return make_gw_error(ErrorCode::InvalidArgument, kNoData, "no valid data after trimming");

    // ---- search ----
    const int ndmax = std::max(p.search.max_data, 1);
    const int ndmin = std::max(p.search.min_data, 0);
    engines::SearchParams sp = p.search;
    sp.max_data = std::max(ndmax, std::max(ndmin, 1));
    auto search = NeighborSearch::create(x, y, z, sp, f32 ? TieOrder::GslibKt3d : opt.tie_order, &def);
    if (!search) return search.error();
    const Eigen::Index kt = p.type == IndicatorKrigeParams::Type::Ordinary ? 1 : 0;

    // ---- nodes ----
    const std::int64_t ncell = def.cell_count();
    std::vector<std::vector<double>> bands(ncut, std::vector<double>(static_cast<std::size_t>(ncell), kNaN));
    NeighborSearch::Scratch scratch;
    std::vector<Neighbor> nb;
    std::vector<double> ccdf(ncut);
    std::size_t n_few = 0, n_singular = 0, n_est = 0, n_viol = 0;
    double worst_viol = 0.0, sum_viol = 0.0;
    std::int64_t cell = 0;
    for (std::int64_t iz = 0; iz < def.nz; ++iz)
        for (std::int64_t iy = 0; iy < def.ny; ++iy)
            for (std::int64_t ix = 0; ix < def.nx; ++ix, ++cell) {
                if ((cell & 255) == 0) {
                    if (ctx.is_cancelled()) return cancelled_error("indicator kriging");
                    ctx.report_progress(static_cast<double>(cell) / static_cast<double>(ncell), "indicator kriging");
                }
                const double x0 = round(def.xmn + static_cast<double>(ix) * def.xsiz);
                const double y0 = round(def.ymn + static_cast<double>(iy) * def.ysiz);
                const double z0 = round(def.zmn + static_cast<double>(iz) * def.zsiz);
                search->find(x0, y0, z0, nb, scratch);
                if (static_cast<int>(nb.size()) < ndmin) {
                    ++n_few;
                    continue;
                }
                const std::size_t na = std::min(nb.size(), static_cast<std::size_t>(ndmax));
                bool singular = false;
                Eigen::VectorXd w;
                for (std::size_t k = 0; k < ncut && !singular; ++k) {
                    if (na == 0) {
                        ccdf[k] = F[k];
                        continue;
                    }
                    if (k == 0 || !median) {
                        const CovarianceModel& c = cov[median ? 0 : k];
                        const auto neq = static_cast<Eigen::Index>(na) + kt;
                        Eigen::MatrixXd a(neq, neq);
                        Eigen::VectorXd r(neq);
                        for (std::size_t i = 0; i < na; ++i) {
                            const std::size_t di = nb[i].index;
                            const auto ii = static_cast<Eigen::Index>(i);
                            for (std::size_t j = 0; j <= i; ++j) {
                                const std::size_t dj = nb[j].index;
                                const double cij = c.cov(x[di] - x[dj], y[di] - y[dj], z[di] - z[dj]);
                                a(ii, static_cast<Eigen::Index>(j)) = a(static_cast<Eigen::Index>(j), ii) = cij;
                            }
                            const double dx = x[di] - x0, dy = y[di] - y0, dz = z[di] - z0;
                            double c0 = c.cov(dx, dy, dz);
                            if (dx == 0.0 && dy == 0.0 && dz == 0.0) c0 -= c.nugget_error();
                            r(ii) = c0;
                        }
                        if (kt) {
                            const auto l = static_cast<Eigen::Index>(na);
                            for (Eigen::Index i = 0; i < l; ++i) a(i, l) = a(l, i) = 1.0;
                            a(l, l) = 0.0;
                            r(l) = 1.0;
                        }
                        Eigen::FullPivLU<Eigen::MatrixXd> lu(a);
                        lu.setThreshold(1e-12);
                        if (!lu.isInvertible()) {
                            singular = true;
                            break;
                        }
                        w = lu.solve(r);
                    }
                    double e = 0.0, sumw = 0.0;
                    for (std::size_t i = 0; i < na; ++i) {
                        const double wi = w(static_cast<Eigen::Index>(i));
                        e += wi * ind[k][nb[i].index];
                        sumw += wi;
                    }
                    if (!kt) e += (1.0 - sumw) * F[k];
                    ccdf[k] = e;
                }
                if (singular) {
                    ++n_singular;
                    continue;
                }
                ++n_est;
                std::vector<double> outv = ccdf;
                if (p.order_relations) {
                    std::size_t moved = 0;
                    double mx = 0.0;
                    outv = correct_order_relations(ccdf, &moved, &mx);
                    n_viol += moved;
                    worst_viol = std::max(worst_viol, mx);
                    for (std::size_t k = 0; k < ncut; ++k) sum_viol += std::abs(outv[k] - ccdf[k]);
                }
                for (std::size_t k = 0; k < ncut; ++k) bands[k][static_cast<std::size_t>(cell)] = outv[k];
            }
    ctx.report_progress(1.0, "indicator kriging");

    if (n_few) notes.push_back(std::to_string(n_few) + " nodes unestimated: fewer than " + std::to_string(ndmin) +
                               " data in the search neighbourhood");
    if (n_singular) notes.push_back(std::to_string(n_singular) + " nodes unestimated: singular kriging system");
    if (p.order_relations) {
        const std::size_t total = n_est * ncut;
        notes.push_back("order relations corrected (ik3d ordrel): " + std::to_string(n_viol) + " of " +
                        std::to_string(total) + " values changed, mean change " +
                        text::format_number(n_viol ? sum_viol / static_cast<double>(n_viol) : 0.0, 4) +
                        ", largest " + text::format_number(worst_viol, 4));
    } else {
        notes.push_back("order relations not corrected: the probabilities are the raw kriged values");
    }

    Grid out;
    out.def = def;
    for (std::size_t k = 0; k < ncut; ++k) {
        const std::string name = engines::indicator_band_name(set.cutoffs[k]);
        out.band_names.push_back(name);
        out.band_notes[name] = "P(Z <= " + text::format_number(set.cutoffs[k], 9) + ")";
    }
    out.bands = std::move(bands);
    if (notes_out) *notes_out = std::move(notes);
    return out;
}

Result<Grid> Ik3D::run(const IndicatorKrigeInputs& in, const IndicatorKrigeParams& p, const GridDef& def,
                       JobContext& ctx) {
    notes_.clear();
    return ik3d(in, p, def, ctx, opt_, &notes_);
}

std::unique_ptr<engines::IService> make_ik3d() { return std::make_unique<Ik3D>(); }

}  // namespace gw::estim
