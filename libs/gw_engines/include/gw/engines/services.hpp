#pragma once
// =============================================================================
//  gw/engines/services.hpp — contract C4: service interfaces and the registry
// =============================================================================
//  Native algorithms are reached through these interfaces. Implementations are
//  adapters around the copied libraries (gs_gridding, vw_core) or new native
//  code (gw_estim); GslibGamv is a GSLIB run behind IExperimentalEngine
//  (registered by gw_gslib). Callers never see the copied libraries' types.
//
//  Threading: compute()/run()/fit() of the typed services are pure functions
//  of their arguments (snapshots), callable on a worker thread; they never
//  touch a Project. IOperation splits a run into prepare (UI thread, reads the
//  project) → compute (worker) → commit (UI thread, writes via commands).
//
//  All services honour JobContext: report progress, return
//  ErrorCode::Cancelled promptly once is_cancelled().
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/experimental.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/ids.hpp"
#include "gw/model/project.hpp"
#include "gw/model/results.hpp"
#include "gw/model/variogram.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gw::engines {

// Detail codes (gw::detail_code). Unsupported options: gw::kNotImplemented.
inline constexpr std::string_view kDuplicateService = "gw.engines.duplicate_service";
inline constexpr std::string_view kUnknownService = "gw.engines.unknown_service";

// ---- parameter structs ------------------------------------------------------------------

// Experimental variogram request (all engines).
struct VariablePair {
    std::string head, tail;                  // column names; equal for direct variograms
    Estimator est = Estimator::Semivariogram;
    double cutoff = 0.0;                     // Indicator only
};
struct ExpVarParams {
    std::vector<VariablePair> variables;     // at least one
    std::vector<Direction3> directions;      // GSLIB convention; omnidirectional = az_tol 90, dip_tol 90
    double lag_spacing = 1.0;
    double lag_tol = 0.5;                    // GSLIB xltol; <= 0 means lag_spacing / 2
    int nlags = 10;
    std::optional<std::string> weight_set;   // declustering weights for pairs
    double tmin = -1e21, tmax = 1e21;        // trimming limits
    bool standardize_sill = false;           // GSLIB isill
    // Polar-grid engine (Gridding Studio): angular sectors over 180°.
    int polar_angle_sectors = 0;             // 0 = engine default
};

// Variogram fitting (Powell = default, LM = VarioWin).
struct FitSpec {
    enum class Weighting : std::uint8_t { Equal, Pairs, PairsOverDistance, Cressie };
    Weighting weighting = Weighting::Pairs;
    std::vector<std::size_t> curves;         // indices into ExperimentalVariogram::curves; empty = all
    double max_lag = 0.0;                    // 0 = all lags
    bool fix_nugget = false;
    bool fix_angles = true;                  // anisotropy angles held at the start model's values
    bool fix_anisotropy_ratios = false;
    bool fix_types = true;                   // structure types never change (only parameters)
    int max_iterations = 500;
    double tolerance = 1e-8;
};
struct FitResult {
    VariogramModel model;
    double objective = 0.0;                  // weighted sum of squares at the optimum
    int iterations = 0;
    bool converged = false;
    std::vector<std::string> notes;
};

// Declustering (cell = VarioWin/GSLIB declus semantics, polygon = VarioWin).
struct DeclusParams {
    enum class Method : std::uint8_t { Cell, Polygon };
    Method method = Method::Cell;
    std::string variable;
    std::string weight_set_name = "declus";  // name of the produced WeightSet
    double tmin = -1e21, tmax = 1e21;
    // Cell: GSLIB declus parameters.
    double anis_y = 1.0, anis_z = 1.0;       // cell anisotropy factors (y/x, z/x)
    int ncell = 24;
    double cmin = 1.0, cmax = 25.0;
    int noff = 8;                            // origin offsets
    bool minimize_mean = true;               // GSLIB iminmax: 0 = look for the minimum declustered mean
                                             // (minimize_mean = true), 1 = maximum (contracts-v2, E36)
    double fixed_cell_size = 0.0;            // > 0: use this size, skip the search
};
struct DeclusOutput {
    WeightSet weights;                       // normalised to mean 1
    DeclusterResult summary;
};

// Score transforms (normal score forward + back-transform with tails).
struct NscoreParams {
    std::string variable;
    std::optional<std::string> weight_set;
    std::string output_column = "";          // "" = "<variable>_ns"
    double tmin = -1e21, tmax = 1e21;
    // Tails used by the back-transform (stored in the table; GSLIB backtr semantics).
    TransformTable::Tail lower{1, 1.0}, upper{1, 1.0};
    std::optional<double> zmin, zmax;        // default: data min/max
};
struct NscoreOutput {
    TransformTable table;
    Column scores;                           // one value per dataset row; NaN where trimmed
};

// Search neighbourhood (GSLIB conventions: radii along the rotated axes).
// Defaults from a model: gw/engines/search.hpp (fill_search_from_model).
//
// max_per_octant (decision E-V-5, docs/conventions.md §4): the same number
// means different sectors per engine. native.krige3d, native.sgsim/sisim and
// GSLIB (kt3d, sgsim, sisim: noct) use GSLIB octants: the eight sign
// combinations of dx, dy, dz in the UNROTATED frame; data on a plane (2D,
// dz = 0) fall into 4 of them, so at most 4·n data are kept. gs.kriging2d
// (Gridding Studio) uses 8 angular sectors of 45° in the search-ellipse frame,
// so at most 8·n. Comparing gs.kriging2d with the others on 2D data, use
// twice the value for the GSLIB-octant engines.
struct SearchParams {
    std::array<double, 3> radii{1e21, 1e21, 1e21};   // major, minor, vertical
    std::array<double, 3> angles{0.0, 0.0, 0.0};     // sang1..3, GSLIB setrot
    int min_data = 1;
    int max_data = 32;
    int max_per_octant = 0;                  // 0 = not used
};

struct KrigeParams {
    enum class Type : std::uint8_t { Simple, Ordinary, NonStationarySimple, ExternalDrift, UniversalDrift };
    Type type = Type::Ordinary;
    std::string variable;
    double simple_mean = 0.0;                // Simple only
    std::array<bool, 9> drift_terms{};       // GSLIB idrif: x y z xx yy zz xy xz yz
    std::optional<std::string> external_drift_variable;   // data column (ExternalDrift)
    std::shared_ptr<const Grid> drift_grid;  // snapshot; band "drift" (or the first) at the target nodes
    SearchParams search;
    std::array<int, 3> block_discretization{1, 1, 1};     // 1,1,1 = point kriging
    // Block weights of gs.kriging2d (3x3 Gauss-Legendre nodes over one cell):
    // GaussLegendre = normalised product weights (Gridding Studio); Surfer = Surfer's
    // table (corners 25/384 instead of 25/324), which reproduces Surfer's block grids
    // (docs/validation/findings.md V-F8). native.krige3d (kt3d discretisation) ignores it.
    enum class BlockRule : std::uint8_t { GaussLegendre, Surfer };
    BlockRule block_rule = BlockRule::GaussLegendre;
    double tmin = -1e21, tmax = 1e21;
    bool output_variance = true;
    // Surfer convention (decision "Std-dev", DEFAULT): the reported kriging
    // variance / standard deviation includes VariogramModel::nugget_error.
    // false = noise-free surface convention (error nugget excluded).
    // Point kriging: sigma2_reported = sigma2_noise_free + nugget_error (§10.3).
    // Block kriging: nothing is added, which is also Surfer's convention (its
    // block standard deviations exclude the error nugget, findings V-F8);
    // estimators say so in a run note.
    bool variance_includes_error_nugget = true;
    bool report_stddev = false;              // band "stddev" instead of "variance"
    // Fix round B (additive; Project::settings().fold_error_nugget): GSLIB has
    // no error nugget. true = GSLIB engines write nugget_error into c0 (an
    // approximation, noted); false = they refuse such a model
    // (gw.convert.error_nugget). Native estimators model the error nugget
    // exactly and only note that the option does not apply.
    bool fold_error_nugget = false;
};

struct SimParams {
    enum class Method : std::uint8_t { SequentialGaussian, SequentialIndicator };
    Method method = Method::SequentialGaussian;
    KrigeParams kriging;                     // type, search, variable
    std::int64_t realizations = 1;
    std::int64_t seed = 69069;               // from Project::next_seed (odd)
    bool assign_data_to_nodes = true;
    int multiple_grid_levels = 0;            // 0 = no multiple-grid search
    bool back_transform = true;              // SGSIM on normal scores: back-transform via the table

    // contracts-v4 (I3, additive). Defaults reproduce the contracts-v3
    // behaviour; a non-default value here wins over the simulator's own
    // options (estim::SgsimOptions / SisimOptions) so every registered
    // service honours it.
    // Previously simulated nodes per kriging system (GSLIB nodmax); < 0 = search.max_data.
    int max_previous_nodes = -1;
    // SISIM only: categorical variable (cutoffs = category codes, pdf) instead of continuous (cdf).
    bool categorical = false;
    // SISIM only: global cdf (continuous) / pdf (categorical) at the cutoffs of the
    // IndicatorModelSet, used as SK means; empty = computed from the data (weight_set).
    std::vector<double> global_distribution;
    // SISIM: value range and tails of the class interpolation (GSLIB zmin/zmax,
    // ltail/middle/utail: 1 linear, 2 power, 3 tabulated, 4 hyperbolic upper).
    // SGSIM: zmin/zmax and lower/upper tails of the normal-score table SGSIM
    // builds itself (no SimInputs::transform); middle_tail is not used.
    std::optional<double> zmin, zmax;          // nullopt = data min / max
    TransformTable::Tail lower_tail{1, 1.0}, middle_tail{1, 1.0}, upper_tail{1, 1.0};
    // Declustering weight set: SGSIM's own normal-score table / SISIM's global
    // cdf from the data and its tabulated tails. nullopt = equal weights.
    std::optional<std::string> weight_set;
    // Fix round B (additive; Project::settings().sill_policy): Gaussian
    // simulation in normal-score space with a model whose total sill is not 1.
    // native.sgsim and gslib.sgsim apply it identically (engines::
    // apply_normal_score_policy / the GSLIB converter). The error nugget is
    // governed by kriging.fold_error_nugget in both. Ignored by SISIM.
    SillPolicy sill_policy = SillPolicy::Require;
};
// What a simulator conditions on; pointers stay owned by the caller (snapshots).
struct SimInputs {
    const Dataset* data = nullptr;
    const VariogramModel* model = nullptr;              // SequentialGaussian
    const IndicatorModelSet* indicator_models = nullptr; // SequentialIndicator
    const TransformTable* transform = nullptr;          // normal-score table, if any
};

// ---- service interfaces ----------------------------------------------------------------------
enum class ServiceKind : std::uint8_t {
    Operation, ExperimentalEngine, VariogramFitter, Declusterer, Transform, Estimator, Simulator,
    VariogramMapEngine,   // contracts-v3
    Interpolator,         // leftovers round (E-G-10): deterministic 2D gridding, no variogram model
    Cokriger,             // leftovers round (item 3): cokriging with an LMC or Markov model 1
    IndicatorKriger,      // D46: indicator kriging with an IndicatorModelSet (ccdf bands)
};
[[nodiscard]] std::string_view service_kind_name(ServiceKind) noexcept;

class IService {
public:
    virtual ~IService() = default;
    [[nodiscard]] virtual std::string_view id() const = 0;   // stable id, e.g. "vw.directional"
};

class IExperimentalEngine : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::ExperimentalEngine;
    [[nodiscard]] virtual Result<ExperimentalVariogram> compute(const Dataset&, const ExpVarParams&,
                                                                JobContext&) = 0;
    // Leftovers round (review services L1; additive, as IEstimator::run_notes at
    // contracts-v3): notes of the last compute() on this instance (conventions
    // applied, request options not used). Callers copy them into the RunRecord.
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
};

class IVariogramFitter : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::VariogramFitter;
    [[nodiscard]] virtual Result<FitResult> fit(const ExperimentalVariogram&, const VariogramModel& start,
                                                const FitSpec&, JobContext&) = 0;
};

class IDeclusterer : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Declusterer;
    [[nodiscard]] virtual Result<DeclusOutput> run(const Dataset&, const DeclusParams&, JobContext&) = 0;
};

class ITransform : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Transform;
    [[nodiscard]] virtual Result<NscoreOutput> forward(const Dataset&, const NscoreParams&, JobContext&) = 0;
    // Back-transform of normal scores y using the table and its tails.
    [[nodiscard]] virtual Result<std::vector<double>> back(const TransformTable&, std::span<const double> y,
                                                           JobContext&) = 0;
};

// Fix round B: what an external program behind a service did (gslib.kt3d,
// gslib.sgsim, gslib.sisim). Runners copy it into the RunRecord
// (Project::RunCompletion::par_text / backend_values / backend_version).
struct BackendRun {
    std::string program;                     // "kt3d"
    std::string backend_version;
    std::string par_text;                    // the .par file as written
    nlohmann::json values;                   // final program values (field -> value)
    std::vector<std::string> console_tail;
    int exit_code = 0;
};

class IEstimator : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Estimator;
    // Bands: "estimate" and, if requested, "variance" (or "stddev").
    [[nodiscard]] virtual Result<Grid> run(const Dataset&, const VariogramModel&, const KrigeParams&,
                                           const GridDef&, JobContext&) = 0;
    // Leave-one-out cross-validation at the data points. Default: not implemented.
    // contracts-v3: 'grid' (optional) is the target grid of the estimation the
    // cross-validation accompanies; estimators whose search depends on a grid
    // (GSLIB kt3d super blocks, native.krige3d with the GSLIB tie order) use it,
    // others ignore it. Overriders repeat the default argument.
    [[nodiscard]] virtual Result<CrossValidation> cross_validate(const Dataset&, const VariogramModel&,
                                                                 const KrigeParams&, JobContext&,
                                                                 const GridDef* grid = nullptr) {
        (void)grid;
        return not_implemented("cross-validation for this estimator");
    }
    // contracts-v3: run notes of the last run()/cross_validate() call on this
    // instance (conventions applied, options ignored, approximations), in the
    // order produced. Callers copy them into RunRecord::notes (finish_run's
    // RunCompletion::notes). Default: none.
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
    // Fix round B: the external program run of the last call (GSLIB services); nullopt = native.
    [[nodiscard]] virtual std::optional<BackendRun> backend_run() const { return std::nullopt; }
};

class ISimulator : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Simulator;
    // Writes realizations to 'storage' (a .gwgrid file inside the project).
    [[nodiscard]] virtual Result<GridStack> run(const SimInputs&, const SimParams&, const GridDef&,
                                                const std::filesystem::path& storage, JobContext&) = 0;
    // contracts-v4: run notes of the last run() on this instance (as
    // IEstimator::run_notes); callers copy them into RunCompletion::notes.
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
    // Fix round B: as IEstimator::backend_run.
    [[nodiscard]] virtual std::optional<BackendRun> backend_run() const { return std::nullopt; }
};

// Leftovers round (E-G-10, E-D-3): deterministic gridding methods that need no
// variogram model (Gridding Studio's IDW, Shepard, minimum curvature, RBF, ...).
// Additive contract: IEstimator is a kriging request (VariogramModel +
// KrigeParams, variance bands, cross-validation); forcing these methods into
// it would need a dummy model and a dozen KrigeParams fields each method
// ignores. Instead every interpolator describes its own parameters
// (parameters()), and a request carries them as a JSON object keyed by
// InterpolationParam::key. Dialogs build their forms from parameters(), gwb
// takes --set KEY=VALUE, and the RunRecord stores the resolved object, so a
// re-run repeats the run exactly.
struct InterpolationParam {
    enum class Type : std::uint8_t { Number, Integer, Boolean, Choice };
    std::string key;                         // "power"
    std::string label;                       // UI label
    Type type = Type::Number;
    nlohmann::json default_value;            // number / integer / bool / choice string
    double min = -1e300, max = 1e300;        // Number / Integer: inclusive bounds
    std::vector<std::string> choices;        // Choice: allowed values
    std::string help;                        // tooltip: meaning, units, 0 = unlimited, ...
};
struct InterpParams {
    std::string variable;
    double tmin = -1e21, tmax = 1e21;        // GSLIB trimming (value < tmin or >= tmax dropped)
    nlohmann::json options = nlohmann::json::object();   // key -> value; missing keys take the default
};
// options checked against `params` (types, bounds, choices; unknown keys are an
// error, detail gw.engines.bad_option, except retired keys of older RunRecords,
// which are ignored: gs.min_curvature `use_outside_data`, D48) and completed
// with the defaults.
inline constexpr std::string_view kBadOption = "gw.engines.bad_option";
[[nodiscard]] Result<nlohmann::json> resolve_interpolation_options(const std::vector<InterpolationParam>& params,
                                                                  const nlohmann::json& options);

class IInterpolator : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Interpolator;
    [[nodiscard]] virtual std::vector<InterpolationParam> parameters() const = 0;
    // One band "estimate" (NaN where the method leaves a node blank). 2D only.
    [[nodiscard]] virtual Result<Grid> run(const Dataset&, const InterpParams&, const GridDef&, JobContext&) = 0;
    // As IEstimator::run_notes: notes of the last run() (conventions, diagnostics).
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
};

// ---- cokriging (leftovers round, item 3; additive contract) ------------------------------
// One request for every cokriging engine (native.cokrige3d, gslib.cokb3d). The
// methods are GSLIB cokb3d's (docs/user/cokriging.md):
//   Type::Simple               ktype 0: known means; secondary data are shifted
//                              to the primary mean (z_k - m_k + m_1)
//   Type::OrdinaryStandardized ktype 1: one constraint Σw = 1 over all data,
//                              secondary data shifted to the primary mean
//   Type::OrdinaryTraditional  ktype 2: Σ primary weights = 1, Σ weights of
//                              each secondary = 0 (full cokriging only)
//   Mode::Full        primary + secondary columns of the dataset, LMC of
//                     [primary, secondaries...] (1 or 2 secondaries)
//   Mode::Collocated  primary column + one secondary value per target node from
//                     `secondary_grid` (the target GridDef); model LMC of
//                     [primary, secondary] or Markov model 1 (primary direct
//                     model, correlation, secondary variance)
// Search: one ellipsoid around the target (search.radii/angles) over the data
// locations, nearest first; at most search.max_data primary and
// max_secondary secondary data (cokb3d ndmaxp / ndmaxs); fewer than
// search.min_data data in all = unestimated. Bands "estimate" and "variance"
// (or "stddev"); unestimated nodes are NaN.
struct CokrigeParams {
    enum class Type : std::uint8_t { Simple, OrdinaryStandardized, OrdinaryTraditional };
    enum class Mode : std::uint8_t { Full, Collocated };
    enum class Model : std::uint8_t { Lmc, MarkovModel1 };
    Type type = Type::OrdinaryStandardized;
    Mode mode = Mode::Full;
    Model model = Model::Lmc;
    std::string primary;                       // data column
    std::vector<std::string> secondaries;      // data columns (Full); unused for Collocated
    // Means (primary, then each secondary; Collocated: primary, grid). Empty =
    // the naive means of the data (and of the secondary grid); noted.
    std::vector<double> means;
    double correlation = 0.0;                  // Markov model 1: ρ(primary, secondary) at h = 0
    double secondary_variance = 0.0;           // Markov model 1: variance of the secondary; <= 0 = the grid's
    SearchParams search;                       // max_data = max primary data
    int max_secondary = 8;                     // max secondary data (Full)
    std::array<int, 3> block_discretization{1, 1, 1};
    double tmin = -1e21, tmax = 1e21;
    bool output_variance = true;
    bool report_stddev = false;
};
struct CokrigeInputs {
    const Dataset* data = nullptr;
    const CoregionalizationModel* lmc = nullptr;    // Model::Lmc
    const VariogramModel* primary_model = nullptr;  // Model::MarkovModel1
    std::shared_ptr<const Grid> secondary_grid;     // Mode::Collocated: on the target GridDef; band "secondary" or the first
};
class ICokriger : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Cokriger;
    [[nodiscard]] virtual Result<Grid> run(const CokrigeInputs&, const CokrigeParams&, const GridDef&, JobContext&) = 0;
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
    [[nodiscard]] virtual std::optional<BackendRun> backend_run() const { return std::nullopt; }
};
[[nodiscard]] std::string_view cokrige_type_name(CokrigeParams::Type) noexcept;   // "simple", "ordinary", "ordinary-traditional"
[[nodiscard]] std::optional<CokrigeParams::Type> cokrige_type_from_name(std::string_view) noexcept;

// ---- indicator kriging (D44 → D46; additive contract) -------------------------------------
// One request for every indicator-kriging engine (native.ik3d, gslib.ik3d), the
// method of GSLIB ik3d (continuous variable, cdf):
//   indicators   i(x; z_k) = 1 if z(x) <= z_k, else 0 (the single rule,
//                gw::indicator_code; z_k = IndicatorModelSet::cutoffs, ascending)
//   full IK      one kriging system per cutoff with models[k]
//   median IK    IndicatorModelSet::median_ik: one model (models[0]) and one
//                set of weights per node, applied to every cutoff
//   Type::Simple    Σ w·i + (1 - Σ w)·F(z_k), F = global_cdf (ik3d ktype 0)
//   Type::Ordinary  Σ w = 1 (ktype 1)
//   no datum in the neighbourhood of a cutoff → F(z_k); fewer than
//   search.min_data data, or a singular system → the node is unestimated (NaN)
//   order relations   ik3d/ordrel: values clipped to [0, 1], then the average of
//                the upward-corrected (running max) and downward-corrected
//                (running min) ccdf; order_relations = false keeps the raw
//                kriged values (native only; ik3d always corrects)
// global_cdf: F(z_k) per cutoff (SK means, and the value without data); empty =
// the (declustered when weight_set is given) proportion of data <= z_k.
// Output: one band per cutoff, P(Z <= z_k), named indicator_band_name(k, z_k),
// each with a band note "P(Z <= z_k)".
struct IndicatorKrigeParams {
    enum class Type : std::uint8_t { Simple, Ordinary };
    Type type = Type::Ordinary;
    std::string variable;                      // data column
    std::vector<double> global_cdf;            // one per cutoff, or empty
    std::optional<std::string> weight_set;     // declustering weights for the global cdf
    SearchParams search;                       // ik3d: radii, angles, ndmin, ndmax, noct
    double tmin = -1e21, tmax = 1e21;          // data with z < tmin or z >= tmax are dropped
    bool order_relations = true;
};
struct IndicatorKrigeInputs {
    const Dataset* data = nullptr;
    const IndicatorModelSet* models = nullptr;
};
class IIndicatorKriger : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::IndicatorKriger;
    [[nodiscard]] virtual Result<Grid> run(const IndicatorKrigeInputs&, const IndicatorKrigeParams&, const GridDef&,
                                           JobContext&) = 0;
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
    [[nodiscard]] virtual std::optional<BackendRun> backend_run() const { return std::nullopt; }
};
[[nodiscard]] std::string_view indicator_krige_type_name(IndicatorKrigeParams::Type) noexcept;   // "simple", "ordinary"
[[nodiscard]] std::optional<IndicatorKrigeParams::Type> indicator_krige_type_from_name(std::string_view) noexcept;
// "prob_le_<cutoff>" (the cutoff in the locale-independent short form, e.g. prob_le_2.5).
[[nodiscard]] std::string indicator_band_name(double cutoff);
// Checks an IndicatorModelSet for indicator kriging: at least one cutoff, cutoffs
// finite and strictly ascending, one model per cutoff (or one with median_ik),
// every model valid and bounded. detail gw.engines.bad_indicator_models.
inline constexpr std::string_view kBadIndicatorModels = "gw.engines.bad_indicator_models";
[[nodiscard]] Result<void> validate_indicator_models(const IndicatorModelSet&);
// The global cdf of the request: params.global_cdf when given (one per cutoff,
// each in [0, 1]), else the proportion of the variable's data (trimmed by
// tmin/tmax) at or below each cutoff, weighted by the weight set when given.
// Appends a note saying where it came from.
[[nodiscard]] Result<std::vector<double>> indicator_global_cdf(const Dataset&, const IndicatorModelSet&,
                                                               const IndicatorKrigeParams&,
                                                               std::vector<std::string>* notes = nullptr);

// contracts-v3: variogram map (lag grid) of one variable. Uses from ExpVarParams:
// variables[0], lag_spacing and nlags (lag cells per half axis; the map is
// centred on lag 0), weight_set, tmin/tmax, standardize_sill and, for sector
// engines, polar_angle_sectors. directions are ignored. 2D maps (nz = 1) for
// 2D data; engines may refuse 3D (gw.not_implemented).
class IVariogramMapEngine : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::VariogramMapEngine;
    [[nodiscard]] virtual Result<VariogramMap> compute(const Dataset&, const ExpVarParams&, JobContext&) = 0;
    // Leftovers round (services L1): as IExperimentalEngine::run_notes.
    [[nodiscard]] virtual std::vector<std::string> run_notes() const { return {}; }
};

// Rasterises sector curves into a VariogramMap: `sectors` equal angular sectors
// over [0°, 180°) (curve k centred on azimuth k·180/sectors, GSLIB azimuth),
// fixed lag bins [k·lag, (k+1)·lag), on a lag grid of half-lag cells
// ((4·nlags+1)² cells centred on lag 0). Used by gs.polar_grid.map (WS9's
// Variogram Studio rasterisation, moved here at I2).
[[nodiscard]] VariogramMap rasterize_sector_curves(const ExperimentalVariogram& sectors, int nsectors);

// An operation prepared on the UI thread; computed on a worker; committed on the UI thread.
class IPreparedRun {
public:
    virtual ~IPreparedRun() = default;
    // Worker thread. Must not touch the Project.
    [[nodiscard]] virtual Result<void> compute(JobContext&) = 0;
    // UI thread. Adds results through commands; returns the created object ids
    // (recorded in the RunRecord's outputs).
    [[nodiscard]] virtual Result<std::vector<ObjectId>> commit(Project&) = 0;
};

// A schema-described operation ("native.declus.cell", "native.vario.directional",
// "native.krige3d", …). bound_values are the binder's output for the operation's
// schema (field name -> value, as in ParameterSet::values).
class IOperation : public IService {
public:
    static constexpr ServiceKind kKind = ServiceKind::Operation;
    // UI thread: resolves inputs and takes snapshots.
    [[nodiscard]] virtual Result<std::unique_ptr<IPreparedRun>> prepare(const Project&,
                                                                        const nlohmann::json& bound_values) = 0;
    // Synchronous convenience: prepare + compute + commit on the calling thread
    // (CLI, tests). Does not write a RunRecord; callers do (Project::begin_run).
    [[nodiscard]] Result<std::vector<ObjectId>> run(Project&, const nlohmann::json& bound_values, JobContext&);
};

// ---- registry ---------------------------------------------------------------------------------
struct ServiceInfo {
    std::string id;                          // "gs.polar_grid", "vw.lm", …
    ServiceKind kind = ServiceKind::Operation;
    std::string title;                       // UI label
    bool is_default = false;                 // default service of its kind (e.g. Powell fitter)
};

// Stable ids of the services planned for v1 (registered by their owners).
namespace ids {
inline constexpr std::string_view kPolarGrid       = "gs.polar_grid";      // IExperimentalEngine (WS7a)
inline constexpr std::string_view kDirectional     = "vw.directional";     // IExperimentalEngine (WS4)
inline constexpr std::string_view kGslibGamv       = "gslib.gamv";         // IExperimentalEngine (WS8)
inline constexpr std::string_view kGridded         = "native.gridded";     // IExperimentalEngine (WS12)
inline constexpr std::string_view kPolarGridMap    = "gs.polar_grid.map";  // IVariogramMapEngine, default (contracts-v3)
inline constexpr std::string_view kGslibVarmap     = "gslib.varmap";       // IVariogramMapEngine (contracts-v3, gw_gslib)
inline constexpr std::string_view kPowell          = "gs.powell";          // IVariogramFitter, default (WS7a)
inline constexpr std::string_view kLevenbergMarquardt = "vw.lm";           // IVariogramFitter (WS4)
inline constexpr std::string_view kCellDeclus      = "vw.declus.cell";     // IDeclusterer (WS4)
inline constexpr std::string_view kPolygonDeclus   = "vw.declus.polygon";  // IDeclusterer (WS4)
inline constexpr std::string_view kNormalScore     = "vw.nscore";          // ITransform (WS4)
inline constexpr std::string_view kGsKriging       = "gs.kriging2d";       // IEstimator, 2D (WS7a)
inline constexpr std::string_view kKrige3D         = "native.krige3d";     // IEstimator, 3D (WS7b)
inline constexpr std::string_view kSgsim           = "native.sgsim";       // ISimulator (WS11)
inline constexpr std::string_view kSisim           = "native.sisim";       // ISimulator (WS11)
// Fix round B: GSLIB programs behind the same request types (gw_gslib).
inline constexpr std::string_view kGslibKt3d       = "gslib.kt3d";         // IEstimator
inline constexpr std::string_view kGslibSgsim      = "gslib.sgsim";        // ISimulator
inline constexpr std::string_view kGslibSisim      = "gslib.sisim";        // ISimulator
inline constexpr std::string_view kCokrige3D       = "native.cokrige3d";   // ICokriger (leftovers item 3)
inline constexpr std::string_view kGslibCokb3d     = "gslib.cokb3d";       // ICokriger (leftovers item 3)
inline constexpr std::string_view kIk3D            = "native.ik3d";        // IIndicatorKriger (D46)
inline constexpr std::string_view kGslibIk3d       = "gslib.ik3d";         // IIndicatorKriger (D46)
// Leftovers round (E-G-10): Gridding Studio's deterministic 2D methods (IInterpolator).
inline constexpr std::string_view kGsIdw              = "gs.idw";
inline constexpr std::string_view kGsShepard          = "gs.shepard";
inline constexpr std::string_view kGsMinCurvature     = "gs.min_curvature";
inline constexpr std::string_view kGsRbf              = "gs.rbf";
inline constexpr std::string_view kGsNaturalNeighbour = "gs.natural_neighbour";
inline constexpr std::string_view kGsNearestNeighbour = "gs.nearest_neighbour";
inline constexpr std::string_view kGsMovingAverage    = "gs.moving_average";
inline constexpr std::string_view kGsPolynomial       = "gs.polynomial";
inline constexpr std::string_view kGsLocalPolynomial  = "gs.local_polynomial";
inline constexpr std::string_view kGsTriangulation    = "gs.triangulation";
}  // namespace ids

class ServiceRegistry {
public:
    using Factory = std::function<std::unique_ptr<IService>()>;

    ServiceRegistry();
    ~ServiceRegistry();
    ServiceRegistry(const ServiceRegistry&) = delete;
    ServiceRegistry& operator=(const ServiceRegistry&) = delete;

    // Fails with InvalidArgument (detail "gw.engines.duplicate_service") if the id exists.
    Result<void> add(ServiceInfo, Factory);
    [[nodiscard]] std::vector<ServiceInfo> list(ServiceKind) const;
    [[nodiscard]] std::optional<ServiceInfo> info(std::string_view id) const;
    [[nodiscard]] std::optional<std::string> default_id(ServiceKind) const;
    // nullptr if unknown or of another kind.
    [[nodiscard]] std::unique_ptr<IService> create(ServiceKind, std::string_view id) const;

    template <class I>
    [[nodiscard]] std::unique_ptr<I> create(std::string_view id) const {
        auto s = create(I::kKind, id);
        return std::unique_ptr<I>(static_cast<I*>(s.release()));  // kind checked by create()
    }
    template <class I>
    [[nodiscard]] std::unique_ptr<I> create_default() const {
        auto d = default_id(I::kKind);
        return d ? create<I>(*d) : nullptr;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Registration entry points; each owning workstream implements its own in its
// own source directory (libs/gw_engines/src/gs/, src/vw/). gw_estim and
// gw_gslib provide their own register functions in their libraries.
void register_gs_services(ServiceRegistry&);   // WS7a
void register_vw_services(ServiceRegistry&);   // WS4
// Calls every register_* function of gw_engines.
void register_engine_services(ServiceRegistry&);

}  // namespace gw::engines
