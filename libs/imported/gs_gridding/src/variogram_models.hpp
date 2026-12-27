#pragma once
// =============================================================================
//  gs_gridding/variogram_models.hpp — Task T-036: All 12 theoretical variogram
//  models, unlimited nesting and per-component anisotropy.
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md §1 (anisotropic transform)
//  and §2.2 (all 12 theoretical variogram model components).
//
//  Nested model (Doc 03 §2.2):
//      gamma(dp) = c0 * 1_{||dp|| > 0} + sum_{k=1..M} gamma_k(h_k(dp)),
//      c0 = C_error + C_micro
//  where each component k has its own partial sill C (`scale`), range A
//  (`range`) and its OWN anisotropy (ratio rho_k >= 1, angle theta_k CCW
//  from +X). The dimensionless anisotropic lag is
//
//      u =  cos(theta) dx + sin(theta) dy
//      v = -rho sin(theta) dx + rho cos(theta) dy
//      h = sqrt(u^2 + v^2) / A          (h >= 0)
//
//  A `VariogramComponent` may also carry type == Nugget, in which case its
//  `scale` acts as the nugget contribution with gamma(0) = 0 and gamma(h>0)
//  = scale; `range` and `power` and anisotropy are ignored.
//
//  The number of nested components is unbounded (std::vector).
// =============================================================================

#include "variogram_exp.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <string_view>
#include <vector>
#include <cstddef>

namespace gs::gridding {

// --- The 12 theoretical variogram model components (Doc 03 §2.2 table) -------
enum class VariogramModelType : std::uint8_t {
    Nugget = 0,             // 1  gamma = 0 at h=0, else C_err + C_micro
    Spherical = 1,          // 2  C(3/2 h - 1/2 h^3) for h<1, C for h>=1
    Exponential = 2,        // 3  C(1 - exp(-h))
    Gaussian = 3,           // 4  C(1 - exp(-h^2))
    Linear = 4,             // 5  S * h_aniso, S = C / A (unbounded)
    Power = 5,              // 6  C * h^p, 0 < p < 2 (unbounded)
    Logarithmic = 6,        // 7  C * ln(h + 1)   (unbounded, De Wijsian)
    Quadratic = 7,          // 8  C(2h - h^2) for h<1, C for h>=1
    RationalQuadratic = 8,  // 9  C * h^2 / (1 + h^2)
    Wave = 9,               // 10 C(1 - sin(h)/h), 0 at h=0 (hole effect)
    Cubic = 10,             // 11 C(7h^2 - 35/4 h^3 + 7/2 h^5 - 3/4 h^7) for h<1
    Pentaspherical = 11,    // 12 C(15/8 h - 5/4 h^3 + 3/8 h^5) for h<1
};

inline constexpr int kVariogramModelTypeCount = 12;

[[nodiscard]] inline constexpr std::string_view
variogram_model_name(VariogramModelType t) noexcept {
    switch (t) {
        case VariogramModelType::Nugget:            return "Nugget";
        case VariogramModelType::Spherical:         return "Spherical";
        case VariogramModelType::Exponential:       return "Exponential";
        case VariogramModelType::Gaussian:          return "Gaussian";
        case VariogramModelType::Linear:            return "Linear";
        case VariogramModelType::Power:             return "Power";
        case VariogramModelType::Logarithmic:       return "Logarithmic";
        case VariogramModelType::Quadratic:         return "Quadratic";
        case VariogramModelType::RationalQuadratic: return "RationalQuadratic";
        case VariogramModelType::Wave:              return "Wave";
        case VariogramModelType::Cubic:             return "Cubic";
        case VariogramModelType::Pentaspherical:    return "Pentaspherical";
    }
    return "Unknown";
}

[[nodiscard]] inline constexpr bool is_transition_model(VariogramModelType t) noexcept {
    return t != VariogramModelType::Nugget && t != VariogramModelType::Linear &&
           t != VariogramModelType::Power && t != VariogramModelType::Logarithmic;
}

// Component fields. Naming follows Doc 03: C = Scale (partial sill),
// A = Length/Range, p = Power exponent (Power only), rho/theta = anisotropy.
struct VariogramComponent {
    VariogramModelType type{VariogramModelType::Spherical};
    double scale{0.0};       // C (partial sill); S = C/A for Linear
    double range{1.0};       // A (> 0 except Nugget)
    double power{1.5};       // p in (0, 2), used by Power only
    Anisotropy anisotropy{1.0, 0.0};  // per-component rho, theta (degrees)

    [[nodiscard]] bool is_valid() const noexcept;
};

// Raw anisotropic distance h_aniso = sqrt(u^2 + v^2) and the dimensionless
// lag h = h_aniso / range for a single component (Doc 03 §1).
[[nodiscard]] double anisotropic_distance(const Anisotropy& aniso, double dx,
                                          double dy) noexcept;
[[nodiscard]] double anisotropic_lag(const VariogramComponent& component,
                                     double dx, double dy) noexcept;

// gamma_k(h) evaluated from the dimensionless lag h (>= 0) alone.
// For Nugget, h == 0 gives 0 and h > 0 gives `scale`; for Linear, `range`
// divides h back out (S * h_aniso = (scale/range) * h * range).
[[nodiscard]] double evaluate_component_lag(const VariogramComponent& component,
                                            double h) noexcept;

// gamma_k(dp) for a displacement dp = (x_i - x_j, y_i - y_j).
[[nodiscard]] double evaluate_component(const VariogramComponent& component,
                                        double dx, double dy) noexcept;

// Nested variogram model: optional isotropic nugget (C_error + C_micro)
// plus an unlimited number of directional components.
struct VariogramModel {
    double nugget_error{0.0};   // C_err  (smooths kriging)
    double nugget_micro{0.0};   // C_micro (preserves exactness)
    std::vector<VariogramComponent> components;

    [[nodiscard]] double nugget() const noexcept { return nugget_error + nugget_micro; }
    // Sum of the isotropic nugget fields and the transition-model scales.
    // NOTE: excludes components of type Nugget (kept for existing callers:
    // autofit bounds, reports). Use covariance_c0() for C(0) in kriging.
    [[nodiscard]] double total_sill() const noexcept;
    // Covariance at zero lag C(0) = lim gamma(h -> inf) for bounded models:
    // total_sill() plus the scales of Nugget-type components, so that
    // C(dp) = covariance_c0() - gamma(dp) is consistent with evaluate() (which
    // does include Nugget components). For unbounded components (Linear /
    // Power / Logarithmic) C(0) is not a true sill; Simple kriging must not be
    // used with them (validate_kriging_config rejects it).
    [[nodiscard]] double covariance_c0() const noexcept;
    // True when any component is unbounded (Linear, Power, Logarithmic).
    [[nodiscard]] bool has_unbounded_component() const noexcept;
    [[nodiscard]] std::size_t component_count() const noexcept { return components.size(); }

    // gamma(dp) = c0 * 1_{||dp|| > 0} + sum_k gamma_k(h_k(dp)).
    [[nodiscard]] double evaluate(double dx, double dy) const noexcept;
    // Same but with isotropic lag `r` = ||dp|| for the nugget indicator and
    // each component receiving dp = (r, 0) — i.e. all components isotropic.
    [[nodiscard]] double evaluate_isotropic(double r) const noexcept;

    // Validates finiteness/signs: nugget fields finite and >= 0, every
    // component valid (finite, scale >= 0, range > 0 for non-nugget,
    // 0 < power < 2 for Power, finite anisotropy with ratio >= 1).
    [[nodiscard]] gs::core::Result<void> validate() const;
};

inline constexpr VariogramModelType kAllVariogramModelTypes[kVariogramModelTypeCount] = {
    VariogramModelType::Nugget,   VariogramModelType::Spherical,
    VariogramModelType::Exponential, VariogramModelType::Gaussian,
    VariogramModelType::Linear,   VariogramModelType::Power,
    VariogramModelType::Logarithmic, VariogramModelType::Quadratic,
    VariogramModelType::RationalQuadratic, VariogramModelType::Wave,
    VariogramModelType::Cubic,    VariogramModelType::Pentaspherical,
};

}  // namespace gs::gridding
