// gw/model/variogram.hpp — the unified 3D variogram model (contract C3).
//
// Evaluation follows docs/plan.md §3.1 and docs/conventions.md §3:
//   h_i = ‖ diag(1, 1/anis1, 1/anis2) · R(az, dip, plunge) · d ‖ / A_i
// with R the rotation of GSLIB's setrot (written fresh from the method; no
// Fortran is translated here) and the component formulas f_type(h) of the
// Gridding Studio model table, plus 1 − cos(πh) for HoleEffectCos.
#include "gw/model/variogram.hpp"

#include "gw/model/convention/convert.hpp"
#include "variogram_detail.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <utility>

namespace gw {
namespace {

constexpr std::array<std::string_view, kStructureTypeCount> kTypeNames = {
    "spherical", "exponential", "gaussian", "linear", "power", "logarithmic",
    "quadratic", "rational_quadratic", "wave", "cubic", "pentaspherical", "hole_effect_cos",
};
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Error invalid(std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, convention::kInvalidModel, std::move(msg));
}

}  // namespace

// ---- detail (shared with the converters, see variogram_detail.hpp) -----------------
namespace detail {

Mat3 setrot_rotation(double azimuth_deg, double dip_deg, double plunge_deg) noexcept {
    constexpr double kDeg = std::numbers::pi / 180.0;
    // alpha: major axis direction measured counter-clockwise from +X.
    const double alpha = (90.0 - azimuth_deg) * kDeg;
    const double beta = -dip_deg * kDeg;  // positive dip tilts the major axis upward
    const double theta = plunge_deg * kDeg;
    const double sa = std::sin(alpha), ca = std::cos(alpha);
    const double sb = std::sin(beta), cb = std::cos(beta);
    const double st = std::sin(theta), ct = std::cos(theta);
    Mat3 r{};
    // Row 0: major axis; row 1: minor (horizontal-ish) axis; row 2: vertical axis.
    r[0] = {cb * ca, cb * sa, -sb};
    r[1] = {-ct * sa + st * sb * ca, ct * ca + st * sb * sa, st * cb};
    r[2] = {st * sa + ct * sb * ca, -st * ca + ct * sb * sa, ct * cb};
    return r;
}

double reduced_distance(const Structure& s, double dx, double dy, double dz) noexcept {
    const Mat3 r = setrot_rotation(s.aniso.azimuth, s.aniso.dip, s.aniso.plunge);
    const double u = r[0][0] * dx + r[0][1] * dy + r[0][2] * dz;
    const double v = (r[1][0] * dx + r[1][1] * dy + r[1][2] * dz) / s.aniso.anis1;
    const double w = (r[2][0] * dx + r[2][1] * dy + r[2][2] * dz) / s.aniso.anis2;
    return std::sqrt(u * u + v * v + w * w) / s.length;
}

// The algebraic forms match the Gridding Studio table term for term, so values
// agree with gs_gridding to rounding even at tiny lags (no expm1/log1p).
double component(StructureType type, double c, double p, double h) noexcept {
    if (std::isnan(h)) return std::numeric_limits<double>::quiet_NaN();   // N-74: not the nugget-only 0
    if (!(h > 0.0)) return 0.0;
    switch (type) {
        case StructureType::Spherical:
            return h >= 1.0 ? c : c * (1.5 * h - 0.5 * h * h * h);
        case StructureType::Exponential:
            return c * (1.0 - std::exp(-h));
        case StructureType::Gaussian:
            return c * (1.0 - std::exp(-h * h));
        case StructureType::Linear:
            return c * h;
        case StructureType::Power:
            return c * std::pow(h, p);
        case StructureType::Logarithmic:
            return c * std::log(h + 1.0);
        case StructureType::Quadratic:
            return h >= 1.0 ? c : c * (2.0 * h - h * h);
        case StructureType::RationalQuadratic: {
            const double h2 = h * h;
            return c * h2 / (1.0 + h2);
        }
        case StructureType::Wave:
            return c * (1.0 - std::sin(h) / h);
        case StructureType::Cubic: {
            if (h >= 1.0) return c;
            const double h2 = h * h;
            return c * h2 * (7.0 - 8.75 * h + 3.5 * h2 * h - 0.75 * h2 * h2 * h);
        }
        case StructureType::Pentaspherical: {
            if (h >= 1.0) return c;
            const double h3 = h * h * h;
            return c * (1.875 * h - 1.25 * h3 + 0.375 * h3 * h * h);
        }
        case StructureType::HoleEffectCos:
            return c * (1.0 - std::cos(std::numbers::pi * h));
    }
    return 0.0;
}

Result<void> validate_structure(const Structure& s, std::size_t index, bool allow_negative_sill) {
    const std::string where = "structure " + std::to_string(index) + ": ";
    const auto ti = static_cast<int>(s.type);
    if (ti < 0 || ti >= kStructureTypeCount) return invalid(where + "unknown type");
    if (!std::isfinite(s.sill) || (!allow_negative_sill && s.sill < 0.0))
        return invalid(where + "sill must be finite and >= 0");
    if (!std::isfinite(s.length) || !(s.length > 0.0)) return invalid(where + "length A must be finite and > 0");
    if (s.type == StructureType::Power && (!std::isfinite(s.power) || !(s.power > 0.0) || !(s.power < 2.0)))
        return invalid(where + "power exponent must lie in (0, 2)");
    const auto& a = s.aniso;
    if (!std::isfinite(a.azimuth) || !std::isfinite(a.dip) || !std::isfinite(a.plunge))
        return invalid(where + "angles must be finite");
    if (!std::isfinite(a.anis1) || !(a.anis1 > 0.0) || !std::isfinite(a.anis2) || !(a.anis2 > 0.0))
        return invalid(where + "anisotropy ratios must be finite and > 0");
    return {};
}

double reduce_azimuth(double az) noexcept {
    double r = std::fmod(az, 360.0);
    if (r < 0.0) r += 360.0;
    if (r >= 360.0) r = 0.0;  // -tiny + 360 rounds to 360
    return r;
}

}  // namespace detail

// ---- names ------------------------------------------------------------------------
std::string_view structure_type_name(StructureType t) noexcept {
    const auto i = static_cast<std::size_t>(t);
    return i < kTypeNames.size() ? kTypeNames[i] : std::string_view{};
}

std::optional<StructureType> structure_type_from_name(std::string_view n) noexcept {
    for (std::size_t i = 0; i < kTypeNames.size(); ++i)
        if (kTypeNames[i] == n) return static_cast<StructureType>(i);
    return std::nullopt;
}

std::array<std::array<double, 3>, 3> principal_axes(const Anisotropy3& a) noexcept {
    return detail::setrot_rotation(a.azimuth, a.dip, a.plunge);
}

bool is_bounded(StructureType t) noexcept {
    switch (t) {
        case StructureType::Linear:
        case StructureType::Power:
        case StructureType::Logarithmic:
            return false;
        default:
            return true;
    }
}

// ---- VariogramModel ------------------------------------------------------------------
double VariogramModel::gamma(double dx, double dy, double dz) const noexcept {
    if (dx == 0.0 && dy == 0.0 && dz == 0.0) return 0.0;
    double g = nugget_error + nugget_micro;
    for (const auto& s : structures)
        g += detail::component(s.type, s.sill, s.power, detail::reduced_distance(s, dx, dy, dz));
    return g;
}

double VariogramModel::covariance(double dx, double dy, double dz) const noexcept {
    if (!bounded()) return kNaN;
    return total_sill() - gamma(dx, dy, dz);
}

double VariogramModel::total_sill() const noexcept {
    double s = nugget_error + nugget_micro;
    for (const auto& st : structures)
        if (is_bounded(st.type)) s += st.sill;
    return s;
}

bool VariogramModel::bounded() const noexcept {
    for (const auto& s : structures)
        if (!is_bounded(s.type)) return false;
    return true;
}

double VariogramModel::practical_range(std::size_t i) const noexcept {
    if (i >= structures.size()) return kNaN;
    const auto& s = structures[i];
    switch (s.type) {
        case StructureType::Exponential: return 3.0 * s.length;
        case StructureType::Gaussian: return std::numbers::sqrt3 * s.length;
        // 95 % of the sill: h²/(1+h²) = 0.95 → h = √19.
        case StructureType::RationalQuadratic: return std::sqrt(19.0) * s.length;
        case StructureType::Spherical:
        case StructureType::Quadratic:
        case StructureType::Cubic:
        case StructureType::Pentaspherical:
        case StructureType::Wave:           // periodic types: the length parameter itself
        case StructureType::HoleEffectCos:
            return s.length;
        case StructureType::Linear:
        case StructureType::Power:
        case StructureType::Logarithmic:
            return kNaN;
    }
    return kNaN;
}

Result<void> VariogramModel::validate() const {
    if (!std::isfinite(nugget_error) || nugget_error < 0.0)
        return invalid("nugget_error must be finite and >= 0");
    if (!std::isfinite(nugget_micro) || nugget_micro < 0.0)
        return invalid("nugget_micro must be finite and >= 0");
    for (std::size_t i = 0; i < structures.size(); ++i)
        if (auto r = detail::validate_structure(structures[i], i, false); !r) return r;
    return {};
}

}  // namespace gw
