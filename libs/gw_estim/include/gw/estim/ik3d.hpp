#pragma once
// =============================================================================
//  gw/estim/ik3d.hpp — native 3D indicator kriging (D46), service
//  "native.ik3d" (engines::IIndicatorKriger)
// =============================================================================
//  The method of GSLIB ik3d (continuous variable), written from the program:
//    * data with z < tmin or z >= tmax are dropped; indicators
//      i(x; z_k) = gw::indicator_code(z, z_k) = 1 if z <= z_k, else 0;
//    * neighbours: the data inside the search ellipsoid, nearest first (GSLIB
//      octants when max_per_octant > 0); fewer than min_data → unestimated;
//      the first max_data enter the system;
//    * full IK: one system per cutoff with that cutoff's model; median IK:
//      one system with the single model, its weights used for every cutoff;
//    * simple IK: Σ w·i + (1 - Σ w)·F(z_k); ordinary IK: Σ w = 1;
//    * a singular system leaves the whole node unestimated (NaN);
//    * order relations (ik3d ordrel): clip to [0, 1], average of the upward
//      and downward corrected ccdf.
//  Covariance C(h) = C(0) - γ(h) of each model (error nugget: the target is
//  noise-free, as native.krige3d; GSLIB models have none).
//  Ik3DOptions::gslib_compat reproduces ik3d's neighbour order (super blocks of
//  the target grid, single-precision coordinates, values and cutoffs) for the
//  oracle tests; otherwise ties at equal distance are broken by data index.
// =============================================================================
#include "gw/engines/services.hpp"
#include "gw/estim/search.hpp"

#include <memory>
#include <string>
#include <vector>

namespace gw::estim {

struct Ik3DOptions {
    bool gslib_compat = false;
    TieOrder tie_order = TieOrder::DataIndex;
};

// Order-relation correction of one ccdf (ik3d ordrel, continuous variable).
// Returns the corrected values; `changed` (optional) counts the values that moved
// and `max_change` the largest move.
[[nodiscard]] std::vector<double> correct_order_relations(const std::vector<double>& ccdf, std::size_t* changed = nullptr,
                                                          double* max_change = nullptr);

[[nodiscard]] Result<Grid> ik3d(const engines::IndicatorKrigeInputs&, const engines::IndicatorKrigeParams&,
                                const GridDef&, JobContext&, const Ik3DOptions& = {},
                                std::vector<std::string>* notes = nullptr);

class Ik3D final : public engines::IIndicatorKriger {
public:
    explicit Ik3D(Ik3DOptions opt = {}) : opt_(opt) {}
    [[nodiscard]] std::string_view id() const override { return engines::ids::kIk3D; }
    [[nodiscard]] Result<Grid> run(const engines::IndicatorKrigeInputs&, const engines::IndicatorKrigeParams&,
                                   const GridDef&, JobContext&) override;
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }

private:
    Ik3DOptions opt_;
    std::vector<std::string> notes_;
};

[[nodiscard]] std::unique_ptr<engines::IService> make_ik3d();

}  // namespace gw::estim
