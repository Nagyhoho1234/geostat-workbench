#pragma once
// =============================================================================
//  gw/model/variogram.hpp — contract C3: the unified 3D variogram model (D6)
// =============================================================================
//  One model type for the whole Workbench. It covers
//    * Gridding Studio: 11 transition/unbounded types + error and micro nugget,
//    * VarioWin: spherical, exponential, gaussian, power (+ linear via power),
//    * GSLIB: it = 1..5 with ang1/ang2/ang3 and anis1/anis2, c0 nugget,
//  with full 3D geometric anisotropy per structure.
//
//  Conventions (docs/plan.md §3; docs/conventions.md):
//    LENGTHS follow Gridding Studio: Structure::length is the length parameter
//      A exactly as used in the formula (exponential 1 - exp(-h/A), so the
//      practical range is 3A). This keeps 2D kriging bit-identical with the
//      Surfer-validated gs_gridding code. practical_range() gives display values.
//    ANGLES follow GSLIB setrot.f: azimuth = ang1 clockwise from north (+Y),
//      dip = ang2 (positive tilts the major axis upward), plunge = ang3;
//      anis1 = minor/major, anis2 = vertical/major (horizontal ranges a_hmax,
//      a_hmin = anis1*a_hmax, a_vert = anis2*a_hmax).
//
//  gamma(d) = [d != 0](nugget_error + nugget_micro) + Σ_i f_type(h_i),
//  h_i = ‖ diag(1, 1/anis1, 1/anis2) · R(az, dip, plunge) · d ‖ / A_i.
//  R is setrot.f's rotation without the anisotropy factors.
//
//  Nuggets (Cressie §3.2.1, as verified against Surfer — docs/decisions.md):
//    nugget_micro: micro-scale variance; kriging stays exact at data points.
//                  = GSLIB c0, = VarioWin nugget.
//    nugget_error: measurement-error variance; kriging smooths at data points.
//                  Kriging variance reports include it by default (Surfer
//                  convention, decision "Std-dev"); see engines KrigeParams.
// =============================================================================

#include "gw/model/ids.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw {

enum class StructureType : std::uint8_t {
    Spherical,          // C(1.5h - 0.5h³), h<1; C
    Exponential,        // C(1 - e^-h)
    Gaussian,           // C(1 - e^-h²)
    Linear,             // S·h·A = C·h (slope S = C/A per unit distance), unbounded
    Power,              // C·h^p, 0 < p < 2, unbounded (A conventionally 1)
    Logarithmic,        // C·ln(h + 1), unbounded
    Quadratic,          // C(2h - h²), h<1; C
    RationalQuadratic,  // C·h²/(1 + h²)
    Wave,               // C(1 - sin h / h)   (Gridding Studio "Wave")
    Cubic,              // C(7h² - 35/4 h³ + 7/2 h⁵ - 3/4 h⁷), h<1; C
    Pentaspherical,     // C(15/8 h - 5/4 h³ + 3/8 h⁵), h<1; C
    HoleEffectCos,      // C(1 - cos(π h))    (GSLIB it = 5)
};
inline constexpr int kStructureTypeCount = 12;
[[nodiscard]] std::string_view structure_type_name(StructureType) noexcept;
[[nodiscard]] std::optional<StructureType> structure_type_from_name(std::string_view) noexcept;
[[nodiscard]] bool is_bounded(StructureType) noexcept;

struct Anisotropy3 {
    double azimuth = 0.0;  // ang1, degrees CW from north
    double dip = 0.0;      // ang2, degrees
    double plunge = 0.0;   // ang3, degrees
    double anis1 = 1.0;    // a_hmin / a_hmax, (0, ∞) — values > 1 are allowed (axes swap)
    double anis2 = 1.0;    // a_vert / a_hmax
    [[nodiscard]] bool is_isotropic() const noexcept {
        return anis1 == 1.0 && anis2 == 1.0;
    }
    friend bool operator==(const Anisotropy3&, const Anisotropy3&) = default;
};

// Unit vectors (x east, y north, z up) of the ellipsoid's major, minor and
// third ("vertical") principal axes, as GSLIB setrot rotates them. With dip or
// plunge != 0 the minor axis is not az + 90 and the third axis is not vertical.
[[nodiscard]] std::array<std::array<double, 3>, 3> principal_axes(const Anisotropy3&) noexcept;

struct Structure {
    StructureType type = StructureType::Spherical;
    double sill = 0.0;     // C (partial sill / scale); Linear: C = S·A
    double length = 1.0;   // A > 0, the formula's length parameter (see header comment)
    double power = 1.5;    // Power only, 0 < p < 2
    Anisotropy3 aniso;
    friend bool operator==(const Structure&, const Structure&) = default;
};

struct VariogramModel {
    double nugget_error = 0.0;
    double nugget_micro = 0.0;
    std::vector<Structure> structures;
    // False when the model came from a 2D-only source (Gridding Studio, kb2d);
    // anis2/dip/plunge are then defaults, and 3D use warns.
    bool vertical_defined = true;
    std::string notes;

    // Semivariogram for the separation vector (dx, dy, dz); gamma(0,0,0) = 0.
    [[nodiscard]] double gamma(double dx, double dy, double dz) const noexcept;
    // C(0) - gamma(d) for bounded models (all structures bounded); NaN otherwise.
    [[nodiscard]] double covariance(double dx, double dy, double dz) const noexcept;
    [[nodiscard]] double nugget() const noexcept { return nugget_error + nugget_micro; }
    [[nodiscard]] double total_sill() const noexcept;           // nuggets + Σ sills (bounded part)
    [[nodiscard]] bool bounded() const noexcept;
    // Practical range of structure i along its major axis: 3A (exp), √3·A (gau),
    // A (sph and other compact types); NaN for unbounded types.
    [[nodiscard]] double practical_range(std::size_t i) const noexcept;
    // Parameter validity (A > 0, sills ≥ 0, 0 < p < 2, finite angles, anis > 0).
    [[nodiscard]] Result<void> validate() const;
    friend bool operator==(const VariogramModel&, const VariogramModel&) = default;
};

// One model per cutoff (ik3d, sisim, postik).
struct IndicatorModelSet {
    std::vector<double> cutoffs;
    std::vector<VariogramModel> models;   // same size as cutoffs (or 1 for median IK)
    bool median_ik = false;
};

// Direct and cross models for cokriging (cokb3d). Linear model of coregionalization:
// models[i][j] for variables i, j (symmetric; stored for i <= j).
// Linear model of coregionalization (LMC) for n variables.
//
// Layout of `models` (contracts-v2, E21): n rows, one per variable in the
// order of `variables`. Two shapes are accepted:
//   * full n x n:            models[i][j] is the (cross-)variogram of variables
//                            i and j; only the upper triangle i <= j is read,
//                            models[j][i] is ignored (symmetry is assumed);
//   * packed upper triangle: row i holds n - i models, models[i][k] is the
//                            pair (i, i + k); models[i][0] is the direct model.
// Direct members (i == j) are ordinary models; cross members (i != j) may carry
// negative sills and nuggets. Every member uses the same basic structures with
// their own sills; check_positive_semidefinite() groups structures by type,
// length and anisotropy and checks each coefficient matrix (and both nugget
// matrices).
//
// Leftovers round (item 3): the LMC as matrices. Γ(h) = B0_micro·[h≠0] +
// B0_error·[h≠0] + Σ_k B_k·g_k(h), with g_k the basic structure k at unit sill
// (type, length, exponent and anisotropy; Structure::sill unused) and B_k the
// n×n symmetric coefficient ("sill") matrix of structure k. `.gwproj` stores
// this form (coregionalization_model schema 2, docs/gwproj-v1.md §4).
struct LmcMatrices {
    std::vector<Structure> basic;                           // shapes; sill ignored
    std::vector<std::vector<std::vector<double>>> sills;    // per basic structure, n×n
    std::vector<std::vector<double>> nugget_micro;          // n×n
    std::vector<std::vector<double>> nugget_error;          // n×n
    bool vertical_defined = true;
};

struct CoregionalizationModel {
    std::vector<std::string> variables;
    std::vector<std::vector<VariogramModel>> models;
    // Leftovers round (additive): free text (how the model was built: fit, edit, MM1).
    std::string notes;

    // Number of variables (rows of `models`).
    [[nodiscard]] std::size_t size() const noexcept { return models.size(); }
    // Member (i, j) for either layout (symmetric); nullptr for a bad layout or index.
    [[nodiscard]] const VariogramModel* member(std::size_t i, std::size_t j) const noexcept;
    // Positive semi-definiteness of the LMC is checked and reported, never auto-fixed.
    [[nodiscard]] Result<void> check_positive_semidefinite() const;
    // Full check, in this order, with one detail code each:
    //   kLmcLayout      no variables, variables/models sizes differ, empty or
    //                   duplicate variable names, neither n×n nor packed;
    //   kInvalidModel   member parameters (direct members as VariogramModel::
    //                   validate; cross members may have negative sills/nuggets);
    //   kLmcStructures  a cross member uses a basic structure (non-zero sill)
    //                   that one of its two direct members does not have;
    //   kLmcNotPsd      a nugget or structure coefficient matrix is not PSD.
    [[nodiscard]] Result<void> validate() const;
    // Groups the members' structures into basic structures (same type, length,
    // exponent and anisotropy metric) in first-seen order (members (0,0), (0,1),
    // …, (1,1), …). kLmcLayout for a bad layout. No PSD check.
    [[nodiscard]] Result<LmcMatrices> matrices() const;
    // Full n×n layout; every member carries every basic structure (zero sills
    // included), so all members share the same basic structures.
    [[nodiscard]] static CoregionalizationModel from_matrices(std::vector<std::string> variables,
                                                              const LmcMatrices&);
};

// Smallest eigenvalue of a symmetric matrix (cyclic Jacobi); +inf for an empty one.
[[nodiscard]] double smallest_eigenvalue(const std::vector<std::vector<double>>& symmetric);
// Projection of a symmetric matrix onto the PSD cone (negative eigenvalues set
// to 0): the nearest PSD matrix in the Frobenius norm. Used by the LMC fit.
[[nodiscard]] std::vector<std::vector<double>> nearest_psd(const std::vector<std::vector<double>>& symmetric);

}  // namespace gw
