#pragma once
// =============================================================================
//  gw/estim/sim.hpp — native sequential simulation (WS11): SGSIM, SISIM and
//  post-processing of realization stacks (postsim). Services "native.sgsim"
//  and "native.sisim" (ISimulator).
// =============================================================================
//  Written from the method (Deutsch & Journel 1998, §V.2 sequential Gaussian
//  and §V.3 sequential indicator simulation, §VI.2.x postsim); no GSLIB code
//  is translated. Random numbers are not GSLIB's (ACORN): realizations agree
//  with GSLIB statistically, not value by value.
//
//  Sequential Gaussian simulation (sgsim):
//    * Normal scores. With SimInputs::transform whose source_variable is the
//      kriged variable (or empty), the data are forward-transformed through the
//      table (linear interpolation in z; values outside the table take the end
//      scores) and, with SimParams::back_transform, the realizations are
//      back-transformed with the table's tails (GSLIB backtr semantics). When
//      the table names another variable, the kriged column is taken to hold
//      normal scores already and the table only back-transforms. Without a
//      table and with back_transform, a table is built from the data
//      (SgsimOptions::weight_set, tails); without both, the data are used as
//      they are (already Gaussian) and nothing is back-transformed.
//    * Random path: a permutation of all nodes drawn per realization; with
//      multiple_grid_levels = L > 0 nodes on the grid of spacing 2^L come
//      first, then 2^(L-1), …, 1 (each level in random order).
//    * Neighbourhood: original data through NeighborSearch (KrigeParams::search:
//      radii, angles, min/max data, octants) and previously simulated nodes
//      through a template of grid offsets inside the same ellipsoid, nearest
//      first (at most max_previous_nodes). With assign_data_to_nodes the data
//      are moved to the nearest node (the closest datum wins a node; data
//      outside the grid stay data) and found through the template as well
//      (at most search.max_data of them).
//    * Kriging: Simple (mean 0 in normal-score space, simple_mean otherwise)
//      or Ordinary (falls back to SK at a node without neighbours). The node
//      value is drawn from N(estimate, max(variance, 0)).
//  Sequential indicator simulation (sisim): continuous (cdf at cutoffs) or
//  categorical (pdf of categories), full IK (one model per cutoff) or median
//  IK (one model, IndicatorModelSet::median_ik), SK with the global cdf/pdf or
//  OK; order relations corrected (continuous: clip to [0,1] and average the
//  upward and downward monotone corrections; categorical: clip and
//  renormalise). Continuous values are drawn inside the class with the tail
//  options of SisimOptions.
//
//  Determinism: realization r is a pure function of the inputs, the seed and
//  r (its own random stream), so a run is reproducible for a given seed and
//  does not depend on the thread count (threads work on whole realizations).
//  Progress is reported from the calling thread; cancellation is polled every
//  few hundred nodes and returns ErrorCode::Cancelled.
// =============================================================================

#include "gw/engines/services.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gw::estim {

// Detail codes (gw::detail_code).
inline constexpr std::string_view kSimInvalid = "gw.estim.sim.invalid";
inline constexpr std::string_view kSimNoModel = "gw.estim.sim.no_model";

// ---- simulation options beyond SimParams (defaults = the ISimulator behaviour) ----------

struct SgsimOptions {
    // Previously simulated nodes per kriging system; < 0: search.max_data.
    int max_previous_nodes = -1;
    // Only when sgsim builds its own normal-score table (no SimInputs::transform):
    std::optional<std::string> weight_set;          // declustering weights for the cdf
    TransformTable::Tail lower{1, 1.0}, upper{1, 1.0};
    std::optional<double> zmin, zmax;               // default: data min / max
    // Upper bound on the size of the node search template (offsets nearest first).
    std::size_t max_template = 100000;
};

struct SisimOptions {
    bool categorical = false;                       // false: continuous (cutoffs = thresholds)
    // Global cdf (continuous) or pdf (categorical) at the cutoffs/categories of
    // the IndicatorModelSet; the SK means. Empty: from the data (weight_set).
    std::vector<double> global;
    std::optional<std::string> weight_set;
    int max_previous_nodes = -1;                    // < 0: search.max_data
    // Continuous: value range and the interpolation inside the classes.
    // Options: 1 linear, 2 power (param = omega), 3 tabulated (the data values,
    // weighted by weight_set), 4 hyperbolic (upper tail only, param = omega).
    std::optional<double> zmin, zmax;               // default: data min / max
    TransformTable::Tail lower{1, 1.0}, middle{1, 1.0}, upper{1, 1.0};
    std::size_t max_template = 100000;
};

// contracts-v4: the options a run uses. A SimParams field that differs from
// its default (max_previous_nodes >= 0, categorical, global_distribution,
// weight_set, zmin/zmax, tails other than {1, 1.0}) replaces the option; the
// rest keep the SgsimOptions / SisimOptions values. Both the free functions
// and the registered services apply this, so SimParams alone configures a run.
[[nodiscard]] SgsimOptions effective_options(SgsimOptions, const engines::SimParams&);
[[nodiscard]] SisimOptions effective_options(SisimOptions, const engines::SimParams&);

// Free-function forms (the ISimulator classes forward to these). 'notes'
// receives run notes (conventions applied, options ignored, approximations).
[[nodiscard]] Result<GridStack> sgsim(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                      const std::filesystem::path& storage, JobContext&,
                                      const SgsimOptions& = {}, std::vector<std::string>* notes = nullptr);
[[nodiscard]] Result<GridStack> sisim(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                      const std::filesystem::path& storage, JobContext&,
                                      const SisimOptions& = {}, std::vector<std::string>* notes = nullptr);

// ---- normal-score helpers (used by sgsim; public for tests and callers) --------------

// Standard normal cdf and its inverse (|error| < 1e-15 after one Halley step).
[[nodiscard]] double normal_cdf(double y) noexcept;
[[nodiscard]] double normal_quantile(double p) noexcept;
// z -> y by linear interpolation in the table (end scores outside it).
[[nodiscard]] double forward_transform(const TransformTable&, double z) noexcept;
// y -> z with the table's tails (GSLIB backtr semantics: linear interpolation
// between table entries; tails in cdf space: 1 linear, 2 power, 4 hyperbolic
// upper), clamped to [zmin, zmax].
[[nodiscard]] double back_transform(const TransformTable&, double y) noexcept;
// Normal-score table of values (weights may be empty = equal). Ties share the
// mean score of their cdf interval.
[[nodiscard]] Result<TransformTable> normal_score_table(std::span<const double> values,
                                                        std::span<const double> weights);

// ---- postsim -----------------------------------------------------------------------------

struct PostsimParams {
    enum class Output : std::uint8_t {
        EtypeVariance,      // bands "etype", "variance" (population variance)
        Probability,        // "prob_above" (P[z > cutoff]), "mean_above", "mean_below", "variance"
        Quantile,           // "quantile" (z at cdf = param), "variance"
        Interval,           // "lower", "upper" (symmetric param probability interval), "variance"
    };
    Output output = Output::EtypeVariance;
    double param = 0.0;     // cutoff (Probability), cdf value (Quantile), probability (Interval)
    double tmin = -1e21, tmax = 1e21;   // realization values outside [tmin, tmax) are ignored
};
// Node-wise statistics of a realization stack. The local cdf gives each of the
// n values at a node the probability 1/n centred on it ((i + 0.5)/n for the
// i-th smallest), linearly interpolated, clamped to the extreme values.
// Nodes without values, and conditional means over empty sets, are NaN.
[[nodiscard]] Result<Grid> postsim(const GridStack&, const PostsimParams&, JobContext&);

// ---- services -----------------------------------------------------------------------------

// ISimulator "native.sgsim". notes()/run_notes(): notes of the last run.
class Sgsim final : public engines::ISimulator {
public:
    explicit Sgsim(SgsimOptions opt = {}) : opt_(std::move(opt)) {}
    [[nodiscard]] std::string_view id() const override { return engines::ids::kSgsim; }
    [[nodiscard]] Result<GridStack> run(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                        const std::filesystem::path& storage, JobContext&) override;
    [[nodiscard]] const std::vector<std::string>& notes() const noexcept { return notes_; }
    // contracts-v4: ISimulator::run_notes() (CCR WS11-1).
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }

private:
    SgsimOptions opt_;
    std::vector<std::string> notes_;
};

// ISimulator "native.sisim" (continuous by default; SisimOptions for the rest).
class Sisim final : public engines::ISimulator {
public:
    explicit Sisim(SisimOptions opt = {}) : opt_(std::move(opt)) {}
    [[nodiscard]] std::string_view id() const override { return engines::ids::kSisim; }
    [[nodiscard]] Result<GridStack> run(const engines::SimInputs&, const engines::SimParams&, const GridDef&,
                                        const std::filesystem::path& storage, JobContext&) override;
    [[nodiscard]] const std::vector<std::string>& notes() const noexcept { return notes_; }
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }

private:
    SisimOptions opt_;
    std::vector<std::string> notes_;
};

// Sets params.seed from Project::next_seed() (odd, recorded by the caller in
// the RunRecord) and returns it.
std::int64_t take_project_seed(engines::SimParams& params, Project& project);

// Registers native.sgsim and native.sisim (ISimulator; native.sgsim is the
// default simulator). Called by gw::app::register_all_services.
void register_sim_services(engines::ServiceRegistry&);

}  // namespace gw::estim
