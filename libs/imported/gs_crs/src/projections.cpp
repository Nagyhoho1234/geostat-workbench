// =============================================================================
//  gs_crs/projections.cpp — All 28 Chapter 27 Projections (+ Geographic)
//  backed by PROJ 9.9 C API + native Stirling-interpolation Robinson-Sterling
//  (Task T-017, Spec Ch. 27).
// =============================================================================

#include "projections.hpp"
#include "proj_env.hpp"

#include <proj.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <mutex>
#include <numbers>
#include <sstream>
#include <string>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef ERROR
#undef ERROR
#endif
#elif defined(__linux__)
#include <unistd.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace gs::crs {

using core::ErrorCode;
using core::Point2D;
using core::Result;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

[[nodiscard]] std::string fmt_d(double v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15) << v;
    return os.str();
}

[[nodiscard]] std::string norm_name(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) out.push_back(static_cast<char>(std::tolower(u)));
    }
    return out;
}

// =============================================================================
//  Native Robinson-Sterling Projection (Arthur Robinson 1974 5-deg table +
//  Stirling's 2nd-order central-difference interpolation formula).
//  Distinct from PROJ's default cubic-spline +proj=robin, matching Ch. 27's
//  "Robinson and Robinson-Sterling Projections" with arbitrary lon_0.
// =============================================================================

struct RobinsonSterlingKernel {
    // Official Robinson (1974) table for |phi| = 0, 5, 10, ..., 90 degrees (19 rows).
    static constexpr std::array<double, 19> kPlen = {
        1.0000, 0.9986, 0.9954, 0.9900, 0.9822, 0.9730,
        0.9600, 0.9427, 0.9216, 0.8962, 0.8679, 0.8350,
        0.7986, 0.7597, 0.7186, 0.6732, 0.6213, 0.5722,
        0.5322
    };
    static constexpr std::array<double, 19> kPdfe = {
        0.0000, 0.0620, 0.1240, 0.1860, 0.2480, 0.3100,
        0.3720, 0.4340, 0.4958, 0.5571, 0.6176, 0.6769,
        0.7346, 0.7903, 0.8435, 0.8936, 0.9394, 0.9761,
        1.0000
    };
    static constexpr double kFx = 0.8487;
    static constexpr double kFy = 1.3523;

    double radius_m{6378137.0};
    double lon0_deg{0.0};
    double x0_units{0.0};
    double y0_units{0.0};
    double unit_to_m{1.0};

    // Stirling central-difference interpolation on 5-deg grid (symmetric reflection at 0,
    // quadratic extrapolation/clamping at 90).
    static double stirling_interp(const std::array<double, 19>& tbl,
                                  double abs_lat_deg,
                                  bool odd_sym) noexcept {
        const double u = std::clamp(abs_lat_deg, 0.0, 90.0) / 5.0;
        int idx = static_cast<int>(std::floor(u + 0.5));
        idx = std::clamp(idx, 0, 18);

        auto at = [&](int k) noexcept -> double {
            if (k < 0) return odd_sym ? -tbl[static_cast<std::size_t>(-k)] : tbl[static_cast<std::size_t>(-k)];
            if (k > 18) return tbl[18] + (tbl[18] - tbl[17]) * static_cast<double>(k - 18);
            return tbl[static_cast<std::size_t>(k)];
        };

        if (idx == 18) idx = 17;  // keep central stencil [idx-1, idx, idx+1] inside [0..18]
        const double p = u - static_cast<double>(idx);
        const double y_m1 = at(idx - 1);
        const double y_0 = at(idx);
        const double y_p1 = at(idx + 1);
        // Stirling 2nd-order: y0 + p * (y_{+1} - y_{-1})/2 + (p^2 / 2) * (y_{+1} - 2*y0 + y_{-1})
        const double d1 = 0.5 * (y_p1 - y_m1);
        const double d2 = y_p1 - 2.0 * y_0 + y_m1;
        return y_0 + p * d1 + 0.5 * p * p * d2;
    }

    static double stirling_deriv_deg(const std::array<double, 19>& tbl,
                                     double abs_lat_deg,
                                     bool odd_sym) noexcept {
        const double u = std::clamp(abs_lat_deg, 0.0, 90.0) / 5.0;
        int idx = static_cast<int>(std::floor(u + 0.5));
        idx = std::clamp(idx, 0, 17);
        auto at = [&](int k) noexcept -> double {
            if (k < 0) return odd_sym ? -tbl[static_cast<std::size_t>(-k)] : tbl[static_cast<std::size_t>(-k)];
            return tbl[static_cast<std::size_t>(k)];
        };
        const double p = u - static_cast<double>(idx);
        const double d1 = 0.5 * (at(idx + 1) - at(idx - 1));
        const double d2 = at(idx + 1) - 2.0 * at(idx) + at(idx - 1);
        return (d1 + p * d2) / 5.0;
    }

    [[nodiscard]] Result<Point2D> forward(double lon_deg, double lat_deg) const noexcept {
        if (!std::isfinite(lon_deg) || !std::isfinite(lat_deg) || std::abs(lat_deg) > 90.0) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "Robinson-Sterling: latitude must be in [-90, 90]");
        }
        double dlon = lon_deg - lon0_deg;
        while (dlon > 180.0) dlon -= 360.0;
        while (dlon < -180.0) dlon += 360.0;

        const double abs_lat = std::abs(lat_deg);
        const double plen = stirling_interp(kPlen, abs_lat, /*odd_sym=*/false);
        const double pdfe = stirling_interp(kPdfe, abs_lat, /*odd_sym=*/true);

        const double x_m = kFx * radius_m * (dlon * kDegToRad) * plen;
        const double y_m = std::copysign(kFy * radius_m * pdfe, lat_deg);
        return Point2D{x_m / unit_to_m + x0_units, y_m / unit_to_m + y0_units};
    }

    [[nodiscard]] Result<Point2D> inverse(double x, double y) const noexcept {
        if (!std::isfinite(x) || !std::isfinite(y)) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "Robinson-Sterling: non-finite input coordinates");
        }
        const double x_m = (x - x0_units) * unit_to_m;
        const double y_m = (y - y0_units) * unit_to_m;
        const double target_pdfe = std::abs(y_m) / (kFy * radius_m);
        if (target_pdfe > 1.0 + 1e-9) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "Robinson-Sterling: Y coordinate outside domain");
        }
        const double clamped_pdfe = std::min(target_pdfe, 1.0);

        // Initial guess by piecewise linear lookup, refined via Newton-Raphson.
        double abs_lat = clamped_pdfe * 90.0;
        for (int i = 0; i < 18; ++i) {
            if (clamped_pdfe >= kPdfe[static_cast<std::size_t>(i)] &&
                clamped_pdfe <= kPdfe[static_cast<std::size_t>(i + 1)]) {
                const double span = kPdfe[static_cast<std::size_t>(i + 1)] - kPdfe[static_cast<std::size_t>(i)];
                const double frac = (span > 0.0) ? (clamped_pdfe - kPdfe[static_cast<std::size_t>(i)]) / span : 0.0;
                abs_lat = 5.0 * (static_cast<double>(i) + frac);
                break;
            }
        }
        auto refine_from = [&](double seed) noexcept -> std::pair<double, double> {
            double lat = std::clamp(seed, 0.0, 90.0);
            double best_lat = lat;
            double best_err = std::abs(stirling_interp(kPdfe, lat, true) - clamped_pdfe);
            for (int iter = 0; iter < 24; ++iter) {
                const double f = stirling_interp(kPdfe, lat, true) - clamped_pdfe;
                const double af = std::abs(f);
                if (af < best_err) {
                    best_err = af;
                    best_lat = lat;
                }
                if (af < 1e-14) break;
                const double df = stirling_deriv_deg(kPdfe, lat, true);
                if (std::abs(df) < 1e-15) break;
                lat = std::clamp(lat - f / df, 0.0, 90.0);
            }
            return {best_lat, best_err};
        };

        auto [best_lat, best_err] = refine_from(abs_lat);
        if (best_err > 1e-12) {
            // Near a 5k + 2.5 deg half-interval stencil boundary, probe both adjacent stencils.
            const double half_base = std::floor(abs_lat / 5.0) * 5.0 + 2.5;
            for (double seed : {half_base - 0.05, half_base, half_base + 0.05,
                                half_base - 5.0, half_base + 5.0}) {
                const auto [cand_lat, cand_err] = refine_from(seed);
                if (cand_err < best_err) {
                    best_err = cand_err;
                    best_lat = cand_lat;
                }
            }
        }
        abs_lat = best_lat;

        const double lat_deg = (y_m < 0.0) ? -abs_lat : abs_lat;
        const double plen = stirling_interp(kPlen, abs_lat, false);
        const double dlon_rad = x_m / (kFx * radius_m * plen);
        const double lon_deg = lon0_deg + dlon_rad * kRadToDeg;
        return Point2D{lon_deg, lat_deg};
    }
};

[[nodiscard]] RobinsonSterlingKernel make_rs_kernel(const CustomCrsDef& def) noexcept {
    RobinsonSterlingKernel k{};
    k.radius_m = def.datum.ellipsoid.semi_major_a;
    k.lon0_deg = def.params.central_longitude;
    k.x0_units = def.params.false_easting;
    k.y0_units = def.params.false_northing;
    k.unit_to_m = linear_unit_to_meters(def.params.unit, def.params.custom_unit_to_meters);
    return k;
}

// Append linear unit & false easting/northing terms to a PROJ string.
// NOTE: In PROJ, +x_0 and +y_0 are ALWAYS specified in meters even when
// +units or +to_meter is set! So convert false_easting/northing from CRS units to meters.
void append_xy_and_units(std::string& s, const ProjectionParams& p) {
    const double to_m = linear_unit_to_meters(p.unit, p.custom_unit_to_meters);
    if (p.false_easting != 0.0)  s += " +x_0=" + fmt_d(p.false_easting * to_m);
    if (p.false_northing != 0.0) s += " +y_0=" + fmt_d(p.false_northing * to_m);
    switch (p.unit) {
        case LinearUnit::Meters:            s += " +units=m"; break;
        case LinearUnit::InternationalFeet: s += " +units=ft"; break;
        case LinearUnit::USSurveyFeet:      s += " +units=us-ft"; break;
        case LinearUnit::Kilometers:        s += " +units=km"; break;
        case LinearUnit::StatuteMiles:      s += " +units=mi"; break;
        case LinearUnit::Custom:            s += " +to_meter=" + fmt_d(to_m); break;
    }
}

}  // namespace

// =============================================================================
//  Projection naming & parsing
// =============================================================================

std::string_view projection_name(ProjectionType type) noexcept {
    switch (type) {
        case ProjectionType::Geographic:                 return "Geographic (Lat/Lon)";
        case ProjectionType::AlbersEqualAreaConic:       return "Albers Equal Area Conic";
        case ProjectionType::AzimuthalEquidistant:       return "Azimuthal Equidistant";
        case ProjectionType::Bonne:                      return "Bonne";
        case ProjectionType::Cassini:                    return "Cassini";
        case ProjectionType::EckertIV:                   return "Eckert IV";
        case ProjectionType::EckertVI:                   return "Eckert VI";
        case ProjectionType::EquidistantConic:           return "Equidistant Conic";
        case ProjectionType::EquidistantCylindrical:     return "Equidistant Cylindrical";
        case ProjectionType::Gnomonic:                   return "Gnomonic";
        case ProjectionType::HotineObliqueMercator1Pt:   return "Hotine Oblique Mercator";
        case ProjectionType::HotineObliqueMercator2Pt:   return "Hotine Oblique Mercator 2-Point";
        case ProjectionType::LambertAzimuthalEqualArea:  return "Lambert Azimuthal Equal Area";
        case ProjectionType::LambertConformalConic:      return "Lambert Conformal Conic";
        case ProjectionType::Mercator:                   return "Mercator";
        case ProjectionType::MillerCylindrical:          return "Miller Cylindrical";
        case ProjectionType::Mollweide:                  return "Mollweide";
        case ProjectionType::NewZealandMapGrid:          return "New Zealand Map Grid";
        case ProjectionType::ObliqueMercator:            return "Oblique Mercator";
        case ProjectionType::Orthographic:               return "Orthographic";
        case ProjectionType::Polyconic:                  return "Polyconic";
        case ProjectionType::Robinson:                   return "Robinson";
        case ProjectionType::RobinsonSterling:           return "Robinson-Sterling";
        case ProjectionType::Sinusoidal:                 return "Sinusoidal";
        case ProjectionType::StatePlane:                 return "State Plane Coordinate System";
        case ProjectionType::Stereographic:              return "Stereographic";
        case ProjectionType::TransverseMercator:         return "Transverse Mercator";
        case ProjectionType::UTM:                        return "Universal Transverse Mercator (UTM)";
        case ProjectionType::VanDerGrinten:              return "Van der Grinten";
    }
    return "Unknown";
}

std::optional<ProjectionType> parse_projection_name(std::string_view name) noexcept {
    const std::string n = norm_name(name);
    if (n.empty()) return std::nullopt;
    if (n == "geographic" || n == "latlon" || n == "longlat" || n == "geographiclatlon") return ProjectionType::Geographic;
    if (n == "albers" || n == "albersequalareaconic" || n == "aea") return ProjectionType::AlbersEqualAreaConic;
    if (n == "azimuthalequidistant" || n == "aeqd") return ProjectionType::AzimuthalEquidistant;
    if (n == "bonne") return ProjectionType::Bonne;
    if (n == "cassini" || n == "cassinisoldner" || n == "cass") return ProjectionType::Cassini;
    if (n == "eckertiv" || n == "eckert4" || n == "eck4") return ProjectionType::EckertIV;
    if (n == "eckertvi" || n == "eckert6" || n == "eck6") return ProjectionType::EckertVI;
    if (n == "equidistantconic" || n == "eqdc") return ProjectionType::EquidistantConic;
    if (n == "equidistantcylindrical" || n == "platecarree" || n == "eqc") return ProjectionType::EquidistantCylindrical;
    if (n == "gnomonic" || n == "gnom") return ProjectionType::Gnomonic;
    if (n == "hotineobliquemercator" || n == "hotineobliquemercator1pt" || n == "hotine1pt") return ProjectionType::HotineObliqueMercator1Pt;
    if (n == "hotineobliquemercator2point" || n == "hotineobliquemercator2pt" || n == "hotine2pt") return ProjectionType::HotineObliqueMercator2Pt;
    if (n == "lambertazimuthalequalarea" || n == "laea") return ProjectionType::LambertAzimuthalEqualArea;
    if (n == "lambertconformalconic" || n == "lcc") return ProjectionType::LambertConformalConic;
    if (n == "mercator" || n == "merc") return ProjectionType::Mercator;
    if (n == "millercylindrical" || n == "miller" || n == "mill") return ProjectionType::MillerCylindrical;
    if (n == "mollweide" || n == "moll") return ProjectionType::Mollweide;
    if (n == "newzealandmapgrid" || n == "nzmg") return ProjectionType::NewZealandMapGrid;
    if (n == "obliquemercator" || n == "omerc") return ProjectionType::ObliqueMercator;
    if (n == "orthographic" || n == "ortho") return ProjectionType::Orthographic;
    if (n == "polyconic" || n == "poly") return ProjectionType::Polyconic;
    if (n == "robinson" || n == "robin") return ProjectionType::Robinson;
    if (n == "robinsonsterling" || n == "robinsonstirling") return ProjectionType::RobinsonSterling;
    if (n == "sinusoidal" || n == "sinu") return ProjectionType::Sinusoidal;
    if (n == "stateplane" || n == "stateplanecoordinatesystem" || n == "spcs") return ProjectionType::StatePlane;
    if (n == "stereographic" || n == "stere") return ProjectionType::Stereographic;
    if (n == "transversemercator" || n == "tmerc") return ProjectionType::TransverseMercator;
    if (n == "utm" || n == "universaltransversemercator" || n == "universaltransversemercatorutm") return ProjectionType::UTM;
    if (n == "vandergrinten" || n == "vandg") return ProjectionType::VanDerGrinten;
    return std::nullopt;
}

// =============================================================================
//  PROJ String Builder (all 28 projections + Geographic)
// =============================================================================

Result<std::string> build_proj_string(const CustomCrsDef& def) {
    const ProjectionParams& p = def.params;

    if (def.projection == ProjectionType::StatePlane) {
        if (p.state_plane_epsg <= 0) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "State Plane projection requires a valid positive EPSG zone code");
        }
        return "EPSG:" + std::to_string(p.state_plane_epsg);
    }

    auto datum_terms = build_datum_proj_terms(def.datum);
    if (!datum_terms) return datum_terms.error();

    std::string s;
    switch (def.projection) {
        case ProjectionType::Geographic:
            s = "+proj=longlat";
            break;
        case ProjectionType::AlbersEqualAreaConic:
            s = "+proj=aea +lat_1=" + fmt_d(p.standard_parallel_1) +
                " +lat_2=" + fmt_d(p.standard_parallel_2) +
                " +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::AzimuthalEquidistant:
            s = "+proj=aeqd +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Bonne: {
            const double sp1 = (std::abs(p.standard_parallel_1) < 1e-6) ? 45.0 : p.standard_parallel_1;
            s = "+proj=bonne +lat_1=" + fmt_d(sp1) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        }
        case ProjectionType::Cassini:
            s = "+proj=cass +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::EckertIV:
            s = "+proj=eck4 +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::EckertVI:
            s = "+proj=eck6 +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::EquidistantConic:
            s = "+proj=eqdc +lat_1=" + fmt_d(p.standard_parallel_1) +
                " +lat_2=" + fmt_d(p.standard_parallel_2) +
                " +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::EquidistantCylindrical:
            s = "+proj=eqc +lat_ts=" + fmt_d(p.standard_parallel_1) +
                " +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Gnomonic:
            s = "+proj=gnom +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::HotineObliqueMercator1Pt:
            s = "+proj=omerc +lat_0=" + fmt_d(p.central_latitude) +
                " +lonc=" + fmt_d(p.central_longitude) +
                " +alpha=" + fmt_d(p.azimuth_deg) +
                " +k_0=" + fmt_d(p.scale_factor);
            if (p.rectified_grid_angle_deg.has_value()) {
                s += " +gamma=" + fmt_d(*p.rectified_grid_angle_deg);
            }
            break;
        case ProjectionType::HotineObliqueMercator2Pt:
            s = "+proj=omerc +lat_0=" + fmt_d(p.central_latitude) +
                " +lat_1=" + fmt_d(p.lat_1_pt) +
                " +lon_1=" + fmt_d(p.lon_1_pt) +
                " +lat_2=" + fmt_d(p.lat_2_pt) +
                " +lon_2=" + fmt_d(p.lon_2_pt) +
                " +k_0=" + fmt_d(p.scale_factor);
            break;
        case ProjectionType::LambertAzimuthalEqualArea:
            s = "+proj=laea +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::LambertConformalConic:
            if (p.use_two_standard_parallels) {
                s = "+proj=lcc +lat_1=" + fmt_d(p.standard_parallel_1) +
                    " +lat_2=" + fmt_d(p.standard_parallel_2) +
                    " +lat_0=" + fmt_d(p.central_latitude) +
                    " +lon_0=" + fmt_d(p.central_longitude);
            } else {
                s = "+proj=lcc +lat_1=" + fmt_d(p.standard_parallel_1) +
                    " +lat_0=" + fmt_d(p.central_latitude) +
                    " +lon_0=" + fmt_d(p.central_longitude) +
                    " +k_0=" + fmt_d(p.scale_factor);
            }
            break;
        case ProjectionType::Mercator:
            s = "+proj=merc +lon_0=" + fmt_d(p.central_longitude) +
                " +k_0=" + fmt_d(p.scale_factor);
            break;
        case ProjectionType::MillerCylindrical:
            s = "+proj=mill +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Mollweide:
            s = "+proj=moll +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::NewZealandMapGrid:
            // Standard NZMG defaults if caller kept zeros
            s = "+proj=nzmg +lat_0=" + fmt_d(p.central_latitude != 0.0 ? p.central_latitude : -41.0) +
                " +lon_0=" + fmt_d(p.central_longitude != 0.0 ? p.central_longitude : 173.0);
            break;
        case ProjectionType::ObliqueMercator:
            s = "+proj=omerc +no_uoff +lat_0=" + fmt_d(p.central_latitude) +
                " +lonc=" + fmt_d(p.central_longitude) +
                " +alpha=" + fmt_d(p.azimuth_deg) +
                " +k_0=" + fmt_d(p.scale_factor);
            break;
        case ProjectionType::Orthographic:
            s = "+proj=ortho +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Polyconic:
            s = "+proj=poly +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Robinson:
            s = "+proj=robin +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::RobinsonSterling:
            // Also produce a valid PROJ representation for WKT/inspection while
            // ProjectionEngine uses the native Stirling interpolation kernel.
            s = "+proj=robin +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Sinusoidal:
            s = "+proj=sinu +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::Stereographic:
            s = "+proj=stere +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude) +
                " +k_0=" + fmt_d(p.scale_factor);
            break;
        case ProjectionType::TransverseMercator:
            s = "+proj=tmerc +lat_0=" + fmt_d(p.central_latitude) +
                " +lon_0=" + fmt_d(p.central_longitude) +
                " +k_0=" + fmt_d(p.scale_factor);
            break;
        case ProjectionType::UTM:
            if (p.utm_zone < 1 || p.utm_zone > 60) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "UTM zone must be in [1, 60]");
            }
            s = "+proj=utm +zone=" + std::to_string(p.utm_zone);
            if (p.utm_south) s += " +south";
            break;
        case ProjectionType::VanDerGrinten:
            s = "+proj=vandg +lon_0=" + fmt_d(p.central_longitude);
            break;
        case ProjectionType::StatePlane:
            break;
    }

    if (def.projection != ProjectionType::Geographic && def.projection != ProjectionType::UTM) {
        append_xy_and_units(s, p);
    } else if (def.projection == ProjectionType::UTM && p.unit != LinearUnit::Meters) {
        append_xy_and_units(s, p);
    }

    s += " " + *datum_terms + " +no_defs +type=crs";
    return s;
}

// =============================================================================
//  ProjectionEngine
// =============================================================================

struct ProjectionEngine::Impl {
    mutable std::mutex mu;
    PJ_CONTEXT* ctx{nullptr};
    PJ* crs{nullptr};          // CRS object (for WKT export)
    PJ* xform{nullptr};        // geo -> proj (create) or src -> dst (create_transform)
    std::string proj_str;
    ProjectionType proj_type{ProjectionType::Geographic};
    bool is_transform{false};
    bool use_robinson_sterling{false};
    RobinsonSterlingKernel rs_kernel{};
    bool src_robinson_sterling{false};
    bool dst_robinson_sterling{false};
    RobinsonSterlingKernel src_rs_kernel{};
    RobinsonSterlingKernel dst_rs_kernel{};

    ~Impl() {
        if (xform) proj_destroy(xform);
        if (crs) proj_destroy(crs);
        if (ctx) proj_context_destroy(ctx);
    }
};

ProjectionEngine::ProjectionEngine(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
ProjectionEngine::ProjectionEngine(ProjectionEngine&&) noexcept = default;
ProjectionEngine& ProjectionEngine::operator=(ProjectionEngine&&) noexcept = default;
ProjectionEngine::~ProjectionEngine() = default;

Result<ProjectionEngine> ProjectionEngine::create(const CustomCrsDef& def) {
    auto ps = build_proj_string(def);
    if (!ps) return ps.error();

    auto impl = std::make_unique<Impl>();
    impl->proj_str = *ps;
    impl->proj_type = def.projection;
    impl->is_transform = false;

    impl->ctx = proj_context_create();
    if (!impl->ctx) {
        return core::make_error(ErrorCode::OutOfMemory, "proj_context_create failed");
    }
    configure_proj_context(impl->ctx);

    if (def.projection == ProjectionType::RobinsonSterling) {
        impl->use_robinson_sterling = true;
        impl->rs_kernel = make_rs_kernel(def);
        impl->crs = proj_create(impl->ctx, impl->proj_str.c_str());
        return ProjectionEngine(std::move(impl));
    }

    impl->crs = proj_create(impl->ctx, impl->proj_str.c_str());
    if (!impl->crs) {
        const int err = proj_context_errno(impl->ctx);
        if (!proj_database_available(impl->ctx)) {
            return core::make_error(ErrorCode::InvalidArgument, proj_data_missing_message(),
                                    impl->proj_str);
        }
        return core::make_error(ErrorCode::InvalidArgument,
                                "PROJ failed to create CRS",
                                std::string(proj_errno_string(err)) + " | " + impl->proj_str);
    }

    // Build same-datum geographic <-> projected transform for forward()/inverse().
    if (def.projection == ProjectionType::Geographic) {
        // Identity in geographic degrees.
        impl->xform = nullptr;
        return ProjectionEngine(std::move(impl));
    }

    PJ* geo = proj_crs_get_geodetic_crs(impl->ctx, impl->crs);
    if (!geo) {
        // Fallback: construct matching geographic CRS from datum terms.
        auto dterms = build_datum_proj_terms(def.datum);
        if (!dterms) return dterms.error();
        const std::string geo_str = "+proj=longlat " + *dterms + " +no_defs +type=crs";
        geo = proj_create(impl->ctx, geo_str.c_str());
    }
    if (!geo) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "PROJ failed to extract base geodetic CRS");
    }

    PJ* raw_xf = proj_create_crs_to_crs_from_pj(impl->ctx, geo, impl->crs, nullptr, nullptr);
    proj_destroy(geo);
    if (!raw_xf) {
        const int err = proj_context_errno(impl->ctx);
        return core::make_error(ErrorCode::InvalidArgument,
                                "PROJ failed to build forward/inverse projection",
                                proj_errno_string(err));
    }
    impl->xform = proj_normalize_for_visualization(impl->ctx, raw_xf);
    proj_destroy(raw_xf);
    if (!impl->xform) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "PROJ failed to normalize axis order");
    }

    return ProjectionEngine(std::move(impl));
}

Result<ProjectionEngine> ProjectionEngine::create_transform(const CustomCrsDef& src,
                                                            const CustomCrsDef& dst) {
    auto s_str = build_proj_string(src);
    if (!s_str) return s_str.error();
    auto d_str = build_proj_string(dst);
    if (!d_str) return d_str.error();

    auto impl = std::make_unique<Impl>();
    impl->proj_str = *s_str + " -> " + *d_str;
    impl->proj_type = dst.projection;
    impl->is_transform = true;

    impl->ctx = proj_context_create();
    if (!impl->ctx) {
        return core::make_error(ErrorCode::OutOfMemory, "proj_context_create failed");
    }
    configure_proj_context(impl->ctx);

    const bool src_rs = (src.projection == ProjectionType::RobinsonSterling);
    const bool dst_rs = (dst.projection == ProjectionType::RobinsonSterling);

    std::string proj_src_str = *s_str;
    std::string proj_dst_str = *d_str;
    if (src_rs) {
        impl->src_robinson_sterling = true;
        impl->src_rs_kernel = make_rs_kernel(src);
        CustomCrsDef src_geo = src;
        src_geo.projection = ProjectionType::Geographic;
        auto sg = build_proj_string(src_geo);
        if (!sg) return sg.error();
        proj_src_str = std::move(*sg);
    }
    if (dst_rs) {
        impl->dst_robinson_sterling = true;
        impl->dst_rs_kernel = make_rs_kernel(dst);
        CustomCrsDef dst_geo = dst;
        dst_geo.projection = ProjectionType::Geographic;
        auto dg = build_proj_string(dst_geo);
        if (!dg) return dg.error();
        proj_dst_str = std::move(*dg);
    }

    PJ* raw = proj_create_crs_to_crs(impl->ctx, proj_src_str.c_str(), proj_dst_str.c_str(), nullptr);
    if (!raw) {
        const int err = proj_context_errno(impl->ctx);
        if (!proj_database_available(impl->ctx)) {
            return core::make_error(ErrorCode::CrsMismatch, proj_data_missing_message());
        }
        return core::make_error(ErrorCode::CrsMismatch,
                                "PROJ failed to create CRS-to-CRS transform",
                                proj_errno_string(err));
    }
    impl->xform = proj_normalize_for_visualization(impl->ctx, raw);
    proj_destroy(raw);
    if (!impl->xform) {
        return core::make_error(ErrorCode::CrsMismatch,
                                "PROJ failed to normalize CRS-to-CRS axis order");
    }
    return ProjectionEngine(std::move(impl));
}

Result<Point2D> ProjectionEngine::forward(double lon_deg, double lat_deg) const {
    if (!impl_) return core::make_error(ErrorCode::InvalidArgument, "moved-from ProjectionEngine");
    if (!std::isfinite(lon_deg) || !std::isfinite(lat_deg)) {
        return core::make_error(ErrorCode::InvalidArgument, "non-finite lon/lat");
    }
    if (impl_->use_robinson_sterling) {
        return impl_->rs_kernel.forward(lon_deg, lat_deg);
    }
    if (impl_->is_transform && (impl_->src_robinson_sterling || impl_->dst_robinson_sterling)) {
        Point2D pt{lon_deg, lat_deg};
        if (impl_->src_robinson_sterling) {
            auto geo = impl_->src_rs_kernel.inverse(pt.x, pt.y);
            if (!geo) return geo.error();
            pt = *geo;
        }
        if (impl_->xform) {
            std::lock_guard<std::mutex> lk(impl_->mu);
            proj_errno_reset(impl_->xform);
            const PJ_COORD in = proj_coord(pt.x, pt.y, 0.0, 0.0);
            const PJ_COORD out = proj_trans(impl_->xform, PJ_FWD, in);
            const int err = proj_errno(impl_->xform);
            if (err != 0 || !std::isfinite(out.xy.x) || !std::isfinite(out.xy.y)) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "forward projection failed",
                                        err != 0 ? proj_errno_string(err) : "non-finite output");
            }
            pt = Point2D{out.xy.x, out.xy.y};
        }
        if (impl_->dst_robinson_sterling) {
            return impl_->dst_rs_kernel.forward(pt.x, pt.y);
        }
        return pt;
    }
    if (impl_->proj_type == ProjectionType::Geographic && !impl_->is_transform) {
        return Point2D{lon_deg, lat_deg};
    }

    std::lock_guard<std::mutex> lk(impl_->mu);
    proj_errno_reset(impl_->xform);
    const PJ_COORD in = proj_coord(lon_deg, lat_deg, 0.0, 0.0);
    const PJ_COORD out = proj_trans(impl_->xform, PJ_FWD, in);
    const int err = proj_errno(impl_->xform);
    if (err != 0 || !std::isfinite(out.xy.x) || !std::isfinite(out.xy.y)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "forward projection failed",
                                err != 0 ? proj_errno_string(err) : "non-finite output");
    }
    return Point2D{out.xy.x, out.xy.y};
}

Result<Point2D> ProjectionEngine::inverse(double x, double y) const {
    if (!impl_) return core::make_error(ErrorCode::InvalidArgument, "moved-from ProjectionEngine");
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return core::make_error(ErrorCode::InvalidArgument, "non-finite x/y");
    }
    if (impl_->use_robinson_sterling) {
        return impl_->rs_kernel.inverse(x, y);
    }
    if (impl_->is_transform && (impl_->src_robinson_sterling || impl_->dst_robinson_sterling)) {
        Point2D pt{x, y};
        if (impl_->dst_robinson_sterling) {
            auto geo = impl_->dst_rs_kernel.inverse(pt.x, pt.y);
            if (!geo) return geo.error();
            pt = *geo;
        }
        if (impl_->xform) {
            std::lock_guard<std::mutex> lk(impl_->mu);
            proj_errno_reset(impl_->xform);
            const PJ_COORD in = proj_coord(pt.x, pt.y, 0.0, 0.0);
            const PJ_COORD out = proj_trans(impl_->xform, PJ_INV, in);
            const int err = proj_errno(impl_->xform);
            if (err != 0 || !std::isfinite(out.xy.x) || !std::isfinite(out.xy.y)) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "inverse projection failed",
                                        err != 0 ? proj_errno_string(err) : "non-finite output");
            }
            pt = Point2D{out.xy.x, out.xy.y};
        }
        if (impl_->src_robinson_sterling) {
            return impl_->src_rs_kernel.forward(pt.x, pt.y);
        }
        return pt;
    }
    if (impl_->proj_type == ProjectionType::Geographic && !impl_->is_transform) {
        return Point2D{x, y};
    }

    std::lock_guard<std::mutex> lk(impl_->mu);
    proj_errno_reset(impl_->xform);
    const PJ_COORD in = proj_coord(x, y, 0.0, 0.0);
    const PJ_COORD out = proj_trans(impl_->xform, PJ_INV, in);
    const int err = proj_errno(impl_->xform);
    if (err != 0 || !std::isfinite(out.xy.x) || !std::isfinite(out.xy.y)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "inverse projection failed",
                                err != 0 ? proj_errno_string(err) : "non-finite output");
    }
    double lon = out.xy.x;
    double lat = out.xy.y;
    // PROJ's fixed-order NZMG complex polynomial inverse leaves ~2-3 um residual;
    // one finite-difference Newton polish step closes round-trip to < 1e-10 m.
    if (impl_->proj_type == ProjectionType::NewZealandMapGrid && !impl_->is_transform) {
        constexpr double h = 1e-6;
        for (int iter = 0; iter < 3; ++iter) {
            const PJ_COORD f0 = proj_trans(impl_->xform, PJ_FWD, proj_coord(lon, lat, 0.0, 0.0));
            const double rx = f0.xy.x - x;
            const double ry = f0.xy.y - y;
            if (std::hypot(rx, ry) < 1e-9) break;
            const PJ_COORD fx = proj_trans(impl_->xform, PJ_FWD, proj_coord(lon + h, lat, 0.0, 0.0));
            const PJ_COORD fy = proj_trans(impl_->xform, PJ_FWD, proj_coord(lon, lat + h, 0.0, 0.0));
            const double j00 = (fx.xy.x - f0.xy.x) / h;
            const double j10 = (fx.xy.y - f0.xy.y) / h;
            const double j01 = (fy.xy.x - f0.xy.x) / h;
            const double j11 = (fy.xy.y - f0.xy.y) / h;
            const double det = j00 * j11 - j01 * j10;
            if (std::abs(det) < 1e-18) break;
            lon -= (j11 * rx - j01 * ry) / det;
            lat -= (-j10 * rx + j00 * ry) / det;
        }
    }
    return Point2D{lon, lat};
}

Result<Point2D> ProjectionEngine::transform(double x, double y) const {
    return forward(x, y);
}

Result<std::string> ProjectionEngine::to_wkt2() const {
    if (!impl_ || !impl_->crs) {
        return core::make_error(ErrorCode::InvalidArgument, "no single CRS attached for WKT2 export");
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    const char* w = proj_as_wkt(impl_->ctx, impl_->crs, PJ_WKT2_2019, nullptr);
    if (!w || w[0] == '\0') {
        return core::make_error(ErrorCode::UnsupportedFormat, "PROJ failed to format WKT2");
    }
    return std::string(w);
}

const std::string& ProjectionEngine::proj_string() const noexcept {
    static const std::string kEmpty;
    return impl_ ? impl_->proj_str : kEmpty;
}

ProjectionType ProjectionEngine::projection_type() const noexcept {
    return impl_ ? impl_->proj_type : ProjectionType::Geographic;
}

}  // namespace gs::crs
