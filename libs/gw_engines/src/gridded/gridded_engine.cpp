// "native.gridded" — IExperimentalEngine over a dataset on a regular lattice
// (WS12). See gw/engines/gridded.hpp.
#include "gw/engines/gridded.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>

namespace gw::engines {

namespace gridded {
namespace {

bool is_omni(const Direction3& d) noexcept { return d.az_tol >= 90.0 && d.dip_tol >= 90.0; }

class GriddedEngine final : public IExperimentalEngine {
public:
    std::string_view id() const override { return ids::kGridded; }
    std::vector<std::string> run_notes() const override { return notes_; }

    Result<ExperimentalVariogram> compute(const Dataset& data, const ExpVarParams& p, JobContext& ctx) override {
        notes_.clear();
        if (p.variables.empty()) return make_gw_error(ErrorCode::InvalidArgument, kBadValues, "no variables requested");
        if (p.weight_set) return not_implemented("declustering weights in the gridded engine");
        auto lat = infer_lattice(data);
        if (!lat) return lat.error();
        const GridDef& def = lat->def;
        std::vector<Direction3> dirs = p.directions;
        if (dirs.empty()) dirs.push_back(Direction3{});
        // Services M10 (L1/D33): lattice steps lie on the direction's line, so a
        // bandwidth has no pair to exclude; said in the run instead of ignored silently.
        if (std::any_of(dirs.begin(), dirs.end(), [](const Direction3& d) { return d.bandh < 1e20 || d.bandv < 1e20; }))
            notes_.push_back("native.gridded: bandwidths not used (lattice steps lie on the direction)");

        ExperimentalVariogram out;
        out.engine = ExperimentalVariogram::Engine::Gridded;
        out.nlags = p.nlags;
        out.lag_spacing = p.lag_spacing;
        out.lag_tol = 0.0;
        out.bin_layout = BinLayout::GridSteps;
        out.standardized = p.standardize_sill && std::any_of(p.variables.begin(), p.variables.end(), [](const auto& v) {
                               return v.est == Estimator::Semivariogram || v.est == Estimator::Indicator;
                           });
        std::vector<double> band(static_cast<std::size_t>(def.cell_count()));
        for (const auto& var : p.variables) {
            if (var.head != var.tail) return not_implemented("cross variograms in the gridded engine");
            const Column* col = data.column(var.head);
            if (!col) return make_gw_error(ErrorCode::InvalidArgument, kBadValues, "unknown column " + var.head);
            std::fill(band.begin(), band.end(), std::numeric_limits<double>::quiet_NaN());
            for (std::size_t i = 0; i < lat->cell_of_row.size(); ++i)
                if (lat->cell_of_row[i] >= 0) band[static_cast<std::size_t>(lat->cell_of_row[i])] = col->values[i];
            GriddedParams gp;
            gp.nlags = p.nlags;
            gp.est = var.est;
            gp.cutoff = var.cutoff;
            gp.tmin = p.tmin;
            gp.tmax = p.tmax;
            gp.standardize_sill = p.standardize_sill;
            gp.variable = var.head;
            for (const auto& d : dirs) {
                if (is_omni(d)) {
                    // Pool the axis steps at each lag index (scaled to lag_spacing).
                    gp.steps.clear();
                    for (auto s : axis_steps(def)) {
                        const double len = step_length(def, s);
                        const int k = p.lag_spacing > 0
                                          ? std::max(1, static_cast<int>(std::lround(p.lag_spacing / len)))
                                          : 1;
                        gp.steps.push_back({s.dx * k, s.dy * k, s.dz * k});
                    }
                    auto ev = gridded::compute(def, std::span<const double>(band), gp, ctx);
                    if (!ev) return ev.error();
                    DirectionalCurve pooled = ev->curves.front();
                    pooled.dir = d;
                    for (std::size_t l = 0; l < pooled.lags.size(); ++l) {
                        LagBin acc;
                        double sv = 0, sd = 0, shm = 0, stm = 0;
                        for (const auto& c : ev->curves) {
                            const auto& b = c.lags[l];
                            // N-65: a NaN axis value (e.g. a correlogram with a constant
                            // head on one axis) must not poison the pooled bin.
                            if (b.pairs <= 0 || !std::isfinite(b.value)) continue;
                            const double w = static_cast<double>(b.pairs);
                            acc.pairs += b.pairs;
                            sv += w * b.value;
                            sd += w * b.mean_distance;
                            shm += w * b.head_mean;
                            stm += w * b.tail_mean;
                        }
                        acc.lag_center = p.lag_spacing > 0 ? p.lag_spacing * static_cast<double>(l + 1)
                                                           : pooled.lags[l].lag_center;
                        acc.weight_sum = static_cast<double>(acc.pairs);
                        const double N = static_cast<double>(acc.pairs);
                        acc.value = acc.pairs > 0 ? sv / N : std::numeric_limits<double>::quiet_NaN();
                        acc.mean_distance = acc.pairs > 0 ? sd / N : acc.lag_center;
                        acc.head_mean = acc.pairs > 0 ? shm / N : 0.0;
                        acc.tail_mean = acc.pairs > 0 ? stm / N : 0.0;
                        acc.head_var = acc.tail_var = std::numeric_limits<double>::quiet_NaN();
                        pooled.lags[l] = acc;
                    }
                    out.curves.push_back(std::move(pooled));
                } else {
                    gp.steps = {nearest_step(def, d, p.lag_spacing)};
                    auto ev = gridded::compute(def, std::span<const double>(band), gp, ctx);
                    if (!ev) return ev.error();
                    DirectionalCurve c = std::move(ev->curves.front());
                    c.dir = d;   // the requested direction (the step is its nearest grid direction)
                    out.curves.push_back(std::move(c));
                }
            }
        }
        return out;
    }

private:
    std::vector<std::string> notes_;
};

}  // namespace
}  // namespace gridded

void register_gridded_services(ServiceRegistry& registry) {
    (void)registry.add({std::string(ids::kGridded), ServiceKind::ExperimentalEngine,
                        "Gridded variogram (native, grid axes and diagonals)", false},
                       [] { return std::unique_ptr<IService>(std::make_unique<gridded::GriddedEngine>()); });
}

}  // namespace gw::engines
