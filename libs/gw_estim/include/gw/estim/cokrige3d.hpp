#pragma once
// =============================================================================
//  gw/estim/cokrige3d.hpp — native 3D cokriging (leftovers round, item 3),
//  service "native.cokrige3d" (engines::ICokriger)
// =============================================================================
//  The method of GSLIB cokb3d (newcokb3d.f, Desbarats 1984 / Deutsch &
//  Journel), written from the equations:
//
//    full cokriging   data of the primary and of up to n-1 secondaries at the
//                     data locations; LHS C_{v(a) v(b)}(x_a - x_b) from the
//                     LMC members; RHS C_{1 v(a)}(x_a - x0) (block averaged)
//    collocated       primary data + the secondary at the target node: one
//                     more row [C_12(x_a - x0) ..., C_22(0)], RHS C_12(0);
//                     C_12 from the LMC, or Markov model 1:
//                     C_12(h) = ρ·sqrt(C_22(0)/C_11(0))·C_11(h), C_22(0) the
//                     secondary variance
//    Simple           Σ w z' + (1 - Σ w)·m_1, z' = z_k - m_k + m_1
//    OrdinaryStandardized  constraint Σ w = 1 (all data), z' as above
//    OrdinaryTraditional   Σ w(primary) = 1, Σ w(secondary k) = 0, raw values
//
//  Search: the data locations nearest to the node inside the search ellipsoid,
//  in distance order; each location adds its primary value (while fewer than
//  search.max_data primary) and its secondary values (while fewer than
//  max_secondary in all). Unestimated (NaN): fewer than search.min_data data,
//  fewer data than constraints, or a singular system.
//
//  Variance: C̄(V,V) - Σ w·C̄ - μ·C_11(0) (the constraint rows are scaled by
//  C_11(0), as in cokb3d). cokb3d itself subtracts the unscaled μ (and, for
//  the traditional type, every multiplier); Cokrige3DOptions::gslib_compat
//  reproduces that for the oracle tests. Error nuggets: the target is
//  noise-free (C(0) - nugget_error at zero lag on the right-hand side and in
//  the point variance), as in native.krige3d; GSLIB has no error nugget.
// =============================================================================

#include "gw/engines/services.hpp"
#include "gw/estim/search.hpp"

#include <memory>
#include <string>
#include <vector>

namespace gw::estim {

inline constexpr std::string_view kCokrigeModel = "gw.estim.cokrige_model";   // LMC / MM1 refusals

struct Cokrige3DOptions {
    // GSLIB parity (oracle tests): cokb3d's neighbour order (super blocks of the
    // target grid), single-precision coordinates and values, and cokb3d's
    // variance formula (see the header comment).
    bool gslib_compat = false;
    // Neighbour order among data at equal search distance when !gslib_compat
    // (search.hpp; GslibKt3d uses the target grid as kt3d's super-block grid).
    TieOrder tie_order = TieOrder::DataIndex;
};

[[nodiscard]] Result<Grid> cokrige3d(const engines::CokrigeInputs&, const engines::CokrigeParams&, const GridDef&,
                                     JobContext&, const Cokrige3DOptions& = {},
                                     std::vector<std::string>* notes = nullptr);

class Cokrige3D final : public engines::ICokriger {
public:
    explicit Cokrige3D(Cokrige3DOptions opt = {}) : opt_(opt) {}
    [[nodiscard]] std::string_view id() const override { return engines::ids::kCokrige3D; }
    [[nodiscard]] Result<Grid> run(const engines::CokrigeInputs&, const engines::CokrigeParams&, const GridDef&,
                                   JobContext&) override;
    [[nodiscard]] std::vector<std::string> run_notes() const override { return notes_; }

private:
    Cokrige3DOptions opt_;
    std::vector<std::string> notes_;
};

[[nodiscard]] std::unique_ptr<engines::IService> make_cokrige3d();

}  // namespace gw::estim
