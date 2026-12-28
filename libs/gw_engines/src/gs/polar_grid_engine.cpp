// gs.polar_grid — IExperimentalEngine around gs_gridding's PolarVariogramGrid
// (WS7a, decision D7). The polar grid is 2D: radial bins of width lag_spacing
// starting at 0 ([k*lag, (k+1)*lag), reported at the bin centre) and
// `polar_angle_sectors` angular bins over [0, 180). Each requested direction
// is a cone slice centred on the direction with half-width az_tol, merged
// from the raw cell accumulators (exactly the estimator over all pairs in the
// cone).
#if defined(GW_HAVE_GS_GRIDDING)

#include "gs_adapters.hpp"
#include "gs_bridge.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace gw::engines::gsadapt {

namespace {

std::optional<gs::gridding::VariogramEstimator> gs_estimator(Estimator e, bool cross) noexcept {
    using G = gs::gridding::VariogramEstimator;
    switch (e) {
        case Estimator::Semivariogram: return cross ? std::nullopt : std::optional<G>(G::Classical);
        case Estimator::CrossSemivariogram: return G::Classical;
        case Estimator::StandardizedSemivariogram: return G::Standardized;
        case Estimator::Covariance: return G::Covariance;
        case Estimator::Correlogram: return G::Correlation;
        default: return std::nullopt;
    }
}

class PolarGridEngine final : public IExperimentalEngine {
public:
    std::string_view id() const override { return ids::kPolarGrid; }
    std::vector<std::string> run_notes() const override { return notes_; }

    Result<ExperimentalVariogram> compute(const Dataset& data, const ExpVarParams& p, JobContext& ctx) override {
        notes_.clear();
        if (p.variables.empty())
            return make_gw_error(ErrorCode::InvalidArgument, kNoCurves, "no variables requested");
        if (p.weight_set) return not_implemented("declustering weights in the polar-grid engine");
        if (!(p.lag_spacing > 0.0) || p.nlags < 1)
            return make_gw_error(ErrorCode::InvalidArgument, kNoCurves, "lag_spacing must be > 0 and nlags >= 1");
        // Leftovers round (services L1): options the cone slices cannot honour are refused.
        if (p.standardize_sill) return not_implemented("standardize_sill (GSLIB isill) in the polar-grid engine");
        std::vector<Direction3> dirs = p.directions;
        if (dirs.empty()) dirs.push_back(Direction3{});   // omnidirectional
        for (const auto& d : dirs) {
            if (d.dip_tol < 90.0 && d.dip != 0.0)
                return make_gw_error(ErrorCode::InvalidArgument, kNot2D,
                                     "the polar-grid engine is 2D; directions must be horizontal");
            if (d.bandh < kNoBandwidth)
                return not_implemented("a horizontal bandwidth (bandh) in the polar-grid engine");
        }
        notes_.push_back("gs.polar_grid: fixed lag bins [k*lag, (k+1)*lag), reported at the bin centre");
        if (p.lag_tol > 0.0 && std::abs(p.lag_tol - 0.5 * p.lag_spacing) > 1e-9 * p.lag_spacing)
            notes_.push_back("gs.polar_grid: lag tolerance " + std::to_string(p.lag_tol) +
                             " not used (bins are one lag wide)");

        gs::gridding::PolarGridConfig cfg;
        cfg.radial_bins = p.nlags;
        cfg.angular_bins = p.polar_angle_sectors > 0 ? p.polar_angle_sectors : 180;
        cfg.max_distance = p.lag_spacing * p.nlags;
        gs::gridding::PolarComputeOptions opt;
        opt.job = &ctx;

        ExperimentalVariogram out;
        out.engine = ExperimentalVariogram::Engine::PolarGrid;
        out.bin_layout = BinLayout::HalfOpenFromZero;
        out.standardized = false;   // isill is not applied by this engine (ExpVarParams::standardize_sill ignored)
        out.lag_spacing = p.lag_spacing;
        out.lag_tol = p.lag_spacing / 2.0;   // fixed bins; ExpVarParams::lag_tol is not used
        out.nlags = p.nlags;

        const std::size_t nvar = p.variables.size();
        for (std::size_t iv = 0; iv < nvar; ++iv) {
            const VariablePair& vp = p.variables[iv];
            const bool cross = vp.head != vp.tail;
            const auto est = gs_estimator(vp.est, cross);
            if (!est) return not_implemented("estimator for the polar-grid engine");

            auto head = extract_samples(data, vp.head, p.tmin, p.tmax);
            if (!head) return with_cancel_code(head.error());   // review L2
            Result<gs::gridding::PolarVariogramGrid> grid = gs::core::Error{};
            if (!cross) {
                const auto pts = to_point3d(*head);
                grid = gs::gridding::PolarVariogramGrid::compute(pts, cfg, opt);
            } else {
                auto tail = extract_samples(data, vp.tail, p.tmin, p.tmax);
                if (!tail) return with_cancel_code(tail.error());
                // N-5: a cross-variogram needs both variables at the same samples. The
                // per-variable extraction drops NaN/trimmed rows independently; keep only
                // the rows valid for both, otherwise the grid silently switches to a
                // pseudo-cross-variogram (non-collocated inputs).
                {
                    Samples h2, t2;
                    std::size_t i = 0, j = 0;
                    while (i < head->rows.size() && j < tail->rows.size()) {
                        if (head->rows[i] < tail->rows[j]) {
                            ++i;
                        } else if (tail->rows[j] < head->rows[i]) {
                            ++j;
                        } else {
                            h2.points.push_back(head->points[i]);
                            h2.rows.push_back(head->rows[i]);
                            t2.points.push_back(tail->points[j]);
                            t2.rows.push_back(tail->rows[j]);
                            ++i;
                            ++j;
                        }
                    }
                    if (h2.points.empty())
                        return make_gw_error(ErrorCode::InvalidArgument, kNoData,
                                             "cross variogram: no sample has both '" + vp.head + "' and '" +
                                                 vp.tail + "'");
                    *head = std::move(h2);
                    *tail = std::move(t2);
                }
                const auto a = to_point3d(*head);
                const auto b = to_point3d(*tail);
                grid = gs::gridding::PolarVariogramGrid::compute_cross(a, b, cfg, opt);
            }
            if (!grid) return with_cancel_code(grid.error());
            if (ctx.is_cancelled()) return cancelled_error("polar grid variogram");

            for (const auto& d : dirs) {
                DirectionalCurve curve;
                curve.dir = d;
                curve.est = vp.est;
                curve.head = vp.head;
                curve.tail = vp.tail;
                const double half = std::min(std::max(d.az_tol, 0.0), 90.0);
                const auto cells = grid->slice_cone(gs_angle_from_azimuth(d.azimuth), half);
                for (const auto& c : cells) {
                    LagBin b;
                    b.lag_center = c.radius_center();
                    b.mean_distance = c.mean_radius;
                    b.pairs = static_cast<std::int64_t>(c.count);
                    b.weight_sum = static_cast<double>(c.count);
                    b.value = c.value(*est);
                    b.head_mean = c.mean_head;
                    b.tail_mean = c.mean_tail;
                    b.head_var = c.var_head;
                    b.tail_var = c.var_tail;
                    curve.lags.push_back(b);
                }
                out.curves.push_back(std::move(curve));
            }
            ctx.report_progress(static_cast<double>(iv + 1) / static_cast<double>(nvar), "polar grid");
        }
        return out;
    }

private:
    static constexpr double kNoBandwidth = 1e20;   // GSLIB: a bandwidth this large is no limit
    std::vector<std::string> notes_;
};

}  // namespace

std::unique_ptr<IService> make_polar_grid_engine() { return std::make_unique<PolarGridEngine>(); }

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
