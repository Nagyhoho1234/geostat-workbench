#pragma once
// =============================================================================
//  gw/estim/covariance.hpp — cached evaluator of the unified variogram model
// =============================================================================
//  VariogramModel::gamma recomputes the setrot rotation (six sin/cos) for every
//  call. Kriging evaluates millions of separations, so CovarianceModel caches
//  the per-structure rotation and evaluates the same expression in the same
//  operation order: gamma() is bit-identical to VariogramModel::gamma
//  (checked by test_gw_estim).
//
//  Covariance used by the kriging systems:
//    bounded model:   C(d) = total_sill − γ(d),  C(0) = total_sill
//    unbounded model: generalized covariance K − γ(d) with a constant
//                     K = pseudo_sill (only valid with an unbiasedness
//                     constraint: OK / KT; simple kriging is refused).
//  Nuggets (docs/conventions.md §3.3): the matrix diagonal is C(0), which
//  contains both nugget_micro and nugget_error. Between a datum and a
//  noise-free point target at zero lag the covariance is C(0) − nugget_error
//  (micro nugget: exact at data; error nugget: smoothing).
// =============================================================================

#include "gw/model/variogram.hpp"

#include <array>
#include <cstddef>
#include <vector>

namespace gw::estim {

class CovarianceModel {
public:
    CovarianceModel() = default;

    // Validates the model. pseudo_sill_extent: length (data units) over which
    // an unbounded model's pseudo-sill K is taken (K = max γ at that distance
    // along the coordinate axes, plus the nuggets); ignored for bounded models.
    [[nodiscard]] static Result<CovarianceModel> create(const VariogramModel& model,
                                                        double pseudo_sill_extent = 1.0);

    // Semivariogram; identical to VariogramModel::gamma (γ(0) = 0).
    [[nodiscard]] double gamma(double dx, double dy, double dz) const noexcept;
    // C(0) − γ(d) (C(0) at d = 0).
    [[nodiscard]] double cov(double dx, double dy, double dz) const noexcept { return c0_ - gamma(dx, dy, dz); }

    [[nodiscard]] double c0() const noexcept { return c0_; }              // C(0) (or K)
    [[nodiscard]] bool bounded() const noexcept { return bounded_; }
    [[nodiscard]] double nugget_error() const noexcept { return nugget_error_; }
    [[nodiscard]] double nugget_micro() const noexcept { return nugget_micro_; }
    [[nodiscard]] double nugget() const noexcept { return nugget_error_ + nugget_micro_; }

private:
    struct Item {
        StructureType type = StructureType::Spherical;
        double sill = 0.0, length = 1.0, power = 1.5, anis1 = 1.0, anis2 = 1.0;
        std::array<std::array<double, 3>, 3> r{};
    };
    std::vector<Item> items_;
    double nugget_error_ = 0.0, nugget_micro_ = 0.0;
    double c0_ = 0.0;
    bool bounded_ = true;
};

// Rotation of GSLIB setrot without the anisotropy factors (rows: major, minor,
// vertical unit axes in x east / y north / z up). Same expression as gw_model.
[[nodiscard]] std::array<std::array<double, 3>, 3> setrot_rotation(double azimuth_deg, double dip_deg,
                                                                   double plunge_deg) noexcept;

}  // namespace gw::estim
