// gs.kriging2d — IEstimator around gs_gridding's Surfer-validated 2D kriging
// (WS7a, plan §2.5 link 4). The unified model is converted to
// gs::gridding::VariogramModel (exact horizontal section, §3.4.3) and the
// copied KrigingSolver is called unchanged.
//
// Mapping of KrigeParams:
//   Simple -> KrigingDrift::Simple (simple_mean), Ordinary -> Ordinary,
//   UniversalDrift with x,y -> Linear, with x,y,xx,yy,xy -> Quadratic,
//   ExternalDrift (drift_grid) -> External; z terms and NonStationarySimple
//   are refused. block_discretization != 1,1,1 -> GS block kriging (3x3
//   Gauss-Legendre nodes over one grid cell; the count itself is not used);
//   block_rule picks the weights (GaussLegendre = GS, Surfer = Surfer's table).
//   Search: radii[0]/radii[1] -> search ellipse (1e21 = unlimited),
//   angles[0] (azimuth) -> ellipse angle, max_data/min_data -> neighbour
//   limits (max_data >= sample count = global solve), max_per_octant > 0 ->
//   8 sectors.
//   Variance: GS reports the noise-free variance; with
//   variance_includes_error_nugget (default) nugget_error is added for point
//   kriging (§10.3). Blocks: nothing is added (Surfer does the same, findings V-F8).
#if defined(GW_HAVE_GS_GRIDDING)

#include "gs_adapters.hpp"
#include "gs_bridge.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::engines::gsadapt {

namespace {

constexpr double kUnlimited = 1e20;   // GSLIB "no limit" radii are 1e21

Result<gs::gridding::KrigingConfig> make_config(const Dataset&, const VariogramModel& model, const KrigeParams& p,
                                                const GridDef& def, std::size_t nsamples,
                                                std::vector<std::string>* notes = nullptr) {
    gs::gridding::KrigingConfig cfg;
    auto gm = to_gs_model(model, notes);
    if (!gm) return gm.error();
    cfg.model = std::move(*gm);

    using T = KrigeParams::Type;
    using D = gs::gridding::KrigingDrift;
    switch (p.type) {
        case T::Simple:
            cfg.drift = D::Simple;
            cfg.simple_mean = p.simple_mean;
            break;
        case T::Ordinary: cfg.drift = D::Ordinary; break;
        case T::UniversalDrift: {
            const auto& t = p.drift_terms;   // x y z xx yy zz xy xz yz
            if (t[2] || t[5] || t[7] || t[8]) return not_implemented("vertical drift terms in 2D kriging");
            const bool lin = t[0] && t[1];
            const bool quad = t[3] && t[4] && t[6];
            if (lin && quad) cfg.drift = D::Quadratic;
            else if (lin && !t[3] && !t[4] && !t[6]) cfg.drift = D::Linear;
            // N-6: only "no horizontal term at all" is ordinary kriging; a partial linear
            // drift (x only or y only) is not available in GS and must not degrade silently.
            else if (!t[0] && !t[1] && !t[3] && !t[4] && !t[6]) cfg.drift = D::Ordinary;
            else return not_implemented("this drift-term combination (GS supports linear and full quadratic)");
            break;
        }
        case T::ExternalDrift: {
            if (!p.drift_grid) return not_implemented("external drift from a data column (GS needs a drift grid)");
            // Services M10: Gridding Studio's external drift is the constant plus the drift only.
            if (std::any_of(p.drift_terms.begin(), p.drift_terms.end(), [](bool b) { return b; }))
                return not_implemented("external drift together with trend terms (Gridding Studio: constant + "
                                       "external drift only; use native.krige3d or gslib.kt3d)");
            const Grid& g = *p.drift_grid;
            const std::vector<double>* band = g.band("drift");
            if (!band && !g.bands.empty()) band = &g.bands.front();
            if (!band) return make_gw_error(ErrorCode::InvalidArgument, kNoData, "drift grid has no band");
            auto geom = g.def.to_gs2d();
            if (!geom) return geom.error();
            gs::core::Grid2D dg;
            dg.geom = *geom;
            dg.z.resize(band->size());
            for (std::size_t i = 0; i < band->size(); ++i)
                dg.z[i] = std::isfinite((*band)[i]) ? (*band)[i] : gs::core::kNoDataValue;
            dg.recompute_extents();
            cfg.drift = D::External;
            cfg.external_drift = std::move(dg);
            break;
        }
        case T::NonStationarySimple: return not_implemented("non-stationary simple kriging in gs.kriging2d");
    }

    const auto& bd = p.block_discretization;
    if (bd[0] > 1 || bd[1] > 1) {
        cfg.kind = gs::gridding::KrigingKind::Block;
        cfg.block_dx = def.xsiz;
        cfg.block_dy = def.ysiz;
        cfg.block_rule = p.block_rule == KrigeParams::BlockRule::Surfer ? gs::gridding::KrigingBlockRule::Surfer
                                                                        : gs::gridding::KrigingBlockRule::GaussLegendre;
    }

    const auto& s = p.search;
    double rmaj = s.radii[0], rmin = s.radii[1];
    // N-33: an unlimited major radius with a finite minor radius is a band along the
    // azimuth (native search.cpp limits the minor axis), not an unlimited search.
    if (rmaj < kUnlimited || rmin < kUnlimited) {
        double az = s.angles[0];
        if (rmin > rmaj) {   // minor > major: swap the axes
            std::swap(rmaj, rmin);
            az += 90.0;
        }
        cfg.search_radius = rmaj;
        cfg.radius_minor = rmin < kUnlimited ? rmin : rmaj;
        cfg.anisotropy = {rmaj / cfg.radius_minor, gs_angle_from_azimuth(az)};
    }
    if (s.max_data > 0 && static_cast<std::size_t>(s.max_data) < nsamples)
        cfg.max_neighbors = static_cast<std::size_t>(s.max_data);
    cfg.min_neighbors = static_cast<std::size_t>(std::max(1, s.min_data));
    // Review services M8 (leftovers round): every KrigeParams field gs.kriging2d
    // reinterprets is said in a run note.
    if (notes) {
        if (s.min_data < 1)
            notes->push_back("gs.kriging2d: min data " + std::to_string(s.min_data) +
                             " is used as 1 (Gridding Studio needs at least one neighbour; native.krige3d allows 0)");
        if (cfg.kind == gs::gridding::KrigingKind::Block && (bd[0] != 3 || bd[1] != 3 || bd[2] != 1))
            notes->push_back("gs.kriging2d: block discretisation " + std::to_string(bd[0]) + "x" +
                             std::to_string(bd[1]) + "x" + std::to_string(bd[2]) +
                             " only switches block kriging on; Gridding Studio always integrates over the cell "
                             "with 3x3 Gauss-Legendre nodes (the counts are not used)");
        if (p.type == T::ExternalDrift && p.external_drift_variable && !p.external_drift_variable->empty())
            notes->push_back("gs.kriging2d: the external drift is sampled from the drift grid at the data; the "
                             "data column '" + *p.external_drift_variable + "' is not used");
    }
    if (cfg.max_neighbors > 0 && cfg.min_neighbors > cfg.max_neighbors) cfg.min_neighbors = cfg.max_neighbors;
    if (s.max_per_octant > 0) {
        cfg.sectors = 8;
        cfg.max_per_sector = static_cast<std::size_t>(s.max_per_octant);
    }
    cfg.solver_mode = p.output_variance ? gs::gridding::KrigingSolverMode::StdDev
                                        : gs::gridding::KrigingSolverMode::Fast;
    return cfg;
}

double reported_variance(double noise_free, const VariogramModel& m, const KrigeParams& p,
                         const gs::gridding::KrigingConfig& cfg) noexcept {
    if (p.variance_includes_error_nugget && cfg.kind == gs::gridding::KrigingKind::Point)
        return noise_free + m.nugget_error;
    return noise_free;
}

class GsKrigingAdapter final : public IEstimator {
public:
    std::string_view id() const override { return ids::kGsKriging; }

    Result<Grid> run(const Dataset& data, const VariogramModel& model, const KrigeParams& p, const GridDef& def,
                     JobContext& ctx) override {
        if (auto v = def.validate(); !v) return v.error();
        auto geom = def.to_gs2d();
        if (!geom) return geom.error();
        auto smp = extract_samples(data, p.variable, p.tmin, p.tmax);
        if (!smp) return smp.error();
        notes_.clear();
        auto cfg = make_config(data, model, p, def, smp->points.size(), &notes_);
        if (!cfg) return cfg.error();
        if (cfg->kind == gs::gridding::KrigingKind::Block && model.nugget_error > 0.0 && p.output_variance)
            notes_.emplace_back("block kriging: the error nugget is not added to the block variance "
                                "(as in Surfer, docs/validation/findings.md V-F8)");
        auto solver = gs::gridding::KrigingSolver::create(smp->points, *cfg, &ctx);
        if (!solver) return with_cancel_code(solver.error());   // review L2: imported errors

        Grid out;
        out.def = def;
        auto est = solver->evaluate_grid(*geom, &ctx);
        if (!est) return with_cancel_code(est.error());
        std::vector<double> e(est->z.size());
        for (std::size_t i = 0; i < e.size(); ++i) e[i] = nodata_to_nan(est->z[i]);
        out.band_names.push_back("estimate");
        out.bands.push_back(std::move(e));
        if (p.output_variance) {
            auto sd = solver->evaluate_grid_stddev(*geom, &ctx);
            if (!sd) return with_cancel_code(sd.error());
            std::vector<double> v(sd->z.size());
            std::size_t no_variance = 0;
            for (std::size_t i = 0; i < v.size(); ++i) {
                const double s = nodata_to_nan(sd->z[i]);
                const double var = std::isnan(s) ? s : reported_variance(s * s, model, p, *cfg);
                v[i] = p.report_stddev ? std::sqrt(var) : var;
                if (std::isnan(v[i]) && std::isfinite(out.bands.front()[i])) ++no_variance;
            }
            // Review services M8: where Gridding Studio gives no standard deviation (a negative
            // kriging variance) the band is NaN; native.krige3d clamps to 0.
            if (no_variance > 0)
                notes_.push_back("gs.kriging2d: " + std::to_string(no_variance) + " estimated node(s) have no " +
                                 (p.report_stddev ? "standard deviation" : "variance") +
                                 " (negative kriging variance in Gridding Studio): NaN, where native.krige3d "
                                 "reports 0");
            out.band_names.push_back(p.report_stddev ? "stddev" : "variance");
            out.bands.push_back(std::move(v));
        }
        return out;
    }

    // Leave-one-out at the data points with the same configuration.
    // contracts-v3: 'grid' is not used (the GS search does not depend on a grid).
    Result<CrossValidation> cross_validate(const Dataset& data, const VariogramModel& model, const KrigeParams& p,
                                           JobContext& ctx, const GridDef* grid = nullptr) override {
        (void)grid;
        notes_.clear();
        auto smp = extract_samples(data, p.variable, p.tmin, p.tmax);
        if (!smp) return smp.error();
        GridDef unit;   // block size for block kriging: not meaningful at points
        auto cfg = make_config(data, model, p, unit, smp->points.size() - 1, &notes_);
        if (!cfg) return cfg.error();
        if (cfg->kind == gs::gridding::KrigingKind::Block)   // review services M8: said, not silent
            notes_.emplace_back("gs.kriging2d: cross-validation estimates points; the block discretisation is "
                                "not used");
        cfg->kind = gs::gridding::KrigingKind::Point;
        cfg->solver_mode = gs::gridding::KrigingSolverMode::StdDev;

        const std::size_t n = smp->points.size();
        CrossValidation cv;
        std::vector<gs::gridding::PipelinePoint> rest;
        rest.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (ctx.is_cancelled()) return cancelled_error("cross-validation");
            rest.clear();
            for (std::size_t j = 0; j < n; ++j)
                if (j != i) rest.push_back(smp->points[j]);
            const auto& q = smp->points[i];
            auto r = gs::gridding::solve_kriging_node(rest, {q.x, q.y}, *cfg);
            double est = std::numeric_limits<double>::quiet_NaN(), var = est;
            if (r && r->valid) {
                est = r->value;
                var = reported_variance(r->variance, model, p, *cfg);
            }
            cv.rows.push_back(smp->rows[i]);
            cv.true_value.push_back(q.z);
            cv.estimate.push_back(est);
            cv.variance.push_back(var);
            ctx.report_progress(static_cast<double>(i + 1) / static_cast<double>(n), "cross-validation");
        }
        summarize(cv);   // gw/model/results.hpp: shared with native.krige3d and kt3d imports
        return cv;
    }

    // contracts-v3: conversion notes and conventions of the last call.
    std::vector<std::string> run_notes() const override { return notes_; }

private:
    std::vector<std::string> notes_;
};

}  // namespace

std::unique_ptr<IService> make_gs_kriging() { return std::make_unique<GsKrigingAdapter>(); }

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
