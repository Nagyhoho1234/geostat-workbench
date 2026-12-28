#pragma once
// =============================================================================
//  gw/estim/krige3d.hpp — native 3D kriging (WS7b), service "native.krige3d"
// =============================================================================
//  Estimator of one variable on a GridDef (points or blocks) or at the data
//  points (leave-one-out cross-validation), following GSLIB kt3d's method:
//
//    KrigeParams::Type  kt3d ktype   system
//    Simple             0            SK with simple_mean (bounded models only)
//    Ordinary           1            OK (drift_terms ignored, see notes)
//    UniversalDrift     1 + idrif    KT with the monomials of drift_terms
//                                    (x y z xx yy zz xy xz yz) plus the constant
//    ExternalDrift      3            KT with the constant, drift_terms and one
//                                    external drift: data column
//                                    external_drift_variable (or drift_grid
//                                    sampled at the data) and drift_grid at the
//                                    target nodes
//    NonStationarySimple 2           SK with a locally varying mean: data column
//                                    external_drift_variable (or drift_grid at
//                                    the data) and drift_grid at the targets
//
//  Covariances come from the unified model (CovarianceModel, bit-identical to
//  VariogramModel::gamma), so rotated 3D anisotropy per structure is exactly
//  the model's. Search: NeighborSearch (ellipsoid, octants, super blocks).
//  Blocks: nxdis·nydis·nzdis points at the kt3d offsets; the nuggets do not
//  contribute to the block-to-block covariance nor to a datum coinciding with
//  a discretisation point (kt3d convention).
//
//  Variance (docs/conventions.md §3.4): point kriging reports the variance of
//  the noise-free target, plus nugget_error when
//  variance_includes_error_nugget (default, Surfer convention). Blocks add
//  nothing; a note says so when nugget_error > 0.
//
//  Unestimated nodes (NaN): fewer than min_data neighbours, not more
//  neighbours than drift terms, singular system, or no drift value.
//
//  Threads: nodes are processed in fixed chunks by min(JobContext::max_threads
//  (0 = hardware), chunks) threads. Each node is a pure function of the inputs,
//  so results do not depend on the thread count. Progress is reported and
//  cancellation polled from the calling thread only.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/estim/search.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::estim {

// Detail codes (gw::detail_code).
inline constexpr std::string_view kMissingColumn = gw::kUnknownColumn;   // review L2: shared code
inline constexpr std::string_view kNoData = "gw.estim.no_data";
inline constexpr std::string_view kUnboundedSimple = "gw.estim.unbounded_simple_kriging";
inline constexpr std::string_view kMissingDrift = "gw.estim.missing_drift";

// Options beyond KrigeParams (defaults = the IEstimator behaviour).
struct Krige3DOptions {
    // Cross-validation: data within this L1 distance of the validated point are
    // left out as well (kt3d leaves out every datum at the same location).
    // < 0: relative default 1e-9 × data extent.
    double coincidence_tol = -1.0;
    // Nodes per work chunk (fixed, independent of the thread count).
    std::size_t chunk_size = 256;
    // Neighbour order among data at equal search distance. GslibKt3d / GslibKb2d
    // reproduce GSLIB's choice (oracle parity; see search.hpp).
    TieOrder tie_order = TieOrder::DataIndex;
    // GslibKt3d: kt3d's super-block grid. Defaults to the target grid for
    // krige3d(); required for cross-validation in that mode.
    std::optional<GridDef> superblock_grid;
};

// Free-function forms (the IEstimator below forwards to these).
[[nodiscard]] Result<Grid> krige3d(const Dataset&, const VariogramModel&, const engines::KrigeParams&,
                                   const GridDef&, JobContext&, const Krige3DOptions& = {},
                                   std::vector<std::string>* notes = nullptr);
[[nodiscard]] Result<CrossValidation> krige3d_cross_validate(const Dataset&, const VariogramModel&,
                                                             const engines::KrigeParams&, JobContext&,
                                                             const Krige3DOptions& = {},
                                                             std::vector<std::string>* notes = nullptr);

// IEstimator "native.krige3d". notes() holds the run notes of the last call
// (block variance convention, ignored options, …).
class Krige3D final : public engines::IEstimator {
public:
    explicit Krige3D(Krige3DOptions opt = {}) : opt_(opt) {}
    [[nodiscard]] std::string_view id() const override { return engines::ids::kKrige3D; }
    [[nodiscard]] Result<Grid> run(const Dataset&, const VariogramModel&, const engines::KrigeParams&,
                                   const GridDef&, JobContext&) override;
    // contracts-v3: 'grid' = the estimation grid; with TieOrder::GslibKt3d and no
    // Krige3DOptions::superblock_grid it serves as kt3d's super-block grid.
    [[nodiscard]] Result<CrossValidation> cross_validate(const Dataset&, const VariogramModel&,
                                                         const engines::KrigeParams&, JobContext&,
                                                         const GridDef* grid = nullptr) override;
    [[nodiscard]] const std::vector<std::string>& notes() const noexcept { return notes_; }
    // contracts-v3 notes channel (same as notes()).
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }

private:
    Krige3DOptions opt_;
    std::vector<std::string> notes_;
};

[[nodiscard]] std::unique_ptr<engines::IService> make_krige3d();

// Registers native.krige3d (IEstimator) into the registry. gw_engines'
// register_engine_services() does not know gw_estim (dependency order), so
// applications call this next to it.
void register_estim_services(engines::ServiceRegistry&);

}  // namespace gw::estim
