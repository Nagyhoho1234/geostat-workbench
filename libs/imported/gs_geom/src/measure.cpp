// =============================================================================
//  gs_geom/measure.cpp — Planar Measure & Geometry Attributes Engine
//  (Task T-064, Spec Ch. 25 & Ch. 26)
// =============================================================================

#include "measure.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Result;

namespace {

constexpr double kSurveyFootMeters = 1200.0 / 3937.0;  // exact NIST US survey foot
constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

[[nodiscard]] bool uses_geodesic(const MeasureCrsContext& crs) noexcept {
    return crs.space != MeasureSpace::Page && crs.is_spherical && crs.geodesic;
}

[[nodiscard]] Result<void> validate_ellipsoid(double semi_major_a, double inverse_flattening) {
    if (!std::isfinite(semi_major_a) || semi_major_a <= 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "ellipsoid semi_major_a must be finite and > 0");
    }
    if (!std::isfinite(inverse_flattening) || inverse_flattening < 0.0 ||
        (inverse_flattening > 0.0 && inverse_flattening <= 1.0)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "ellipsoid inverse_flattening must be 0 (sphere) or > 1");
    }
    return {};
}

[[nodiscard]] double wrap_deg_360(double deg) noexcept {
    double r = std::fmod(deg, 360.0);
    if (r < 0.0) r += 360.0;
    if (r >= 360.0) r = 0.0;
    return r;
}

[[nodiscard]] double wrap_rad_pi(double rad) noexcept {
    while (rad > kPi) rad -= 2.0 * kPi;
    while (rad < -kPi) rad += 2.0 * kPi;
    return rad;
}

// Authalic latitude beta(phi) and authalic sphere radius^2 for exact
// equal-area mapping of ellipsoid (a, f) onto the authalic sphere.
[[nodiscard]] double authalic_q(double sin_phi, double e, double e2) noexcept {
    const double one_m_e2 = 1.0 - e2;
    const double es = e * sin_phi;
    return one_m_e2 * (sin_phi / (1.0 - es * es) -
                       (0.5 / e) * std::log((1.0 - es) / (1.0 + es)));
}

[[nodiscard]] double geodesic_ring_area_m2(const std::vector<Vertex>& verts,
                                           double a, double inv_f) noexcept {
    const std::size_t n = verts.size();
    if (n < 3) return 0.0;

    const double f = (inv_f > 0.0) ? (1.0 / inv_f) : 0.0;
    const double e2 = f * (2.0 - f);
    const double e = (e2 > 0.0) ? std::sqrt(e2) : 0.0;
    const bool use_ellip = (e2 > 1e-12);
    const double qp = use_ellip ? authalic_q(1.0, e, e2) : 2.0;
    const double rq2 = use_ellip ? (0.5 * a * a * qp) : (a * a);

    auto to_authalic = [&](double lat_deg) noexcept -> double {
        const double phi = std::clamp(lat_deg, -90.0, 90.0) * kDegToRad;
        if (!use_ellip) return phi;
        const double sin_beta = std::clamp(authalic_q(std::sin(phi), e, e2) / qp, -1.0, 1.0);
        return std::asin(sin_beta);
    };

    // Exact spherical excess along geodesic edges on the authalic sphere:
    //   E_i = 2 * atan2(sin(dlam/2) * sin((b1+b2)/2), cos(dlam/2) * cos((b1-b2)/2))
    double excess = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = (i + 1) % n;
        const double lam1 = verts[i].x * kDegToRad;
        const double lam2 = verts[j].x * kDegToRad;
        const double dlam = wrap_rad_pi(lam2 - lam1);
        const double b1 = to_authalic(verts[i].y);
        const double b2 = to_authalic(verts[j].y);
        const double num = std::sin(0.5 * dlam) * std::sin(0.5 * (b1 + b2));
        const double den = std::cos(0.5 * dlam) * std::cos(0.5 * (b1 - b2));
        excess += 2.0 * std::atan2(num, den);
    }

    // Wrap spherical excess modulo 4*pi to handle pole-enclosing or orientation flips.
    double abs_e = std::fabs(excess);
    const double four_pi = 4.0 * kPi;
    abs_e = std::fmod(abs_e, four_pi);
    if (abs_e > 2.0 * kPi) abs_e = four_pi - abs_e;
    return rq2 * abs_e;
}

[[nodiscard]] std::string normalize_unit_token(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc == ' ' || uc == '_' || uc == '-' || uc == '.') continue;
        out.push_back(static_cast<char>(std::tolower(uc)));
    }
    return out;
}

[[nodiscard]] Result<void> validate_crs(const MeasureCrsContext& crs, bool needs_planar) {
    if (!std::isfinite(crs.source_unit_to_meter) || crs.source_unit_to_meter <= 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "source_unit_to_meter must be finite and > 0");
    }
    if (uses_geodesic(crs)) {
        return validate_ellipsoid(crs.semi_major_a, crs.inverse_flattening);
    }
    if (needs_planar && !allows_planar_measurement(crs)) {
        return gs::core::make_error(
            ErrorCode::CrsMismatch,
            "planar Area/Length/Perimeter measurement is not permitted on a spherical CRS");
    }
    return {};
}

[[nodiscard]] bool vertices_finite_2d(const std::vector<Vertex>& verts) noexcept {
    for (const auto& v : verts) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return false;
    }
    return true;
}

// Compute signed area and area-weighted centroid of a closed ring (x, y).
void ring_area_centroid(const std::vector<Vertex>& verts, double& signed_area, Point2D& centroid) noexcept {
    const std::size_t n = verts.size();
    if (n < 3) {
        signed_area = 0.0;
        centroid = {};
        return;
    }
    // Shift to first vertex for numerical stability at large UTM coordinates
    const double ox = verts[0].x;
    const double oy = verts[0].y;
    double a2 = 0.0;
    double cx6 = 0.0;
    double cy6 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = (i + 1) % n;
        const double x0 = verts[i].x - ox;
        const double y0 = verts[i].y - oy;
        const double x1 = verts[j].x - ox;
        const double y1 = verts[j].y - oy;
        const double cross = x0 * y1 - x1 * y0;
        a2 += cross;
        cx6 += (x0 + x1) * cross;
        cy6 += (y0 + y1) * cross;
    }
    signed_area = 0.5 * a2;
    if (std::fabs(a2) > 1e-18) {
        centroid = Point2D{ox + cx6 / (3.0 * a2), oy + cy6 / (3.0 * a2)};
    } else {
        double sx = 0.0, sy = 0.0;
        for (const auto& v : verts) { sx += v.x; sy += v.y; }
        centroid = Point2D{sx / static_cast<double>(n), sy / static_cast<double>(n)};
    }
}

[[nodiscard]] std::string unique_attribute_name(const AttributeTable& table, const std::string& base) {
    if (!table.contains(base)) return base;
    for (std::size_t idx = 1; ; ++idx) {
        std::string cand = base + " " + std::to_string(idx);
        if (!table.contains(cand)) return cand;
    }
}

[[nodiscard]] std::string insert_numeric_unique(AttributeTable& table,
                                                const std::string& base,
                                                double value) {
    std::string key = unique_attribute_name(table, base);
    table.set(key, AttributeValue::numeric(value));
    return key;
}

}  // namespace

// =============================================================================
//  Unit Factors, Names & Conversions (14 Linear / 16 Area)
// =============================================================================

double meters_per_linear_unit(LinearUnit unit) noexcept {
    switch (unit) {
        case LinearUnit::Millimeters:   return 0.001;
        case LinearUnit::Centimeters:   return 0.01;
        case LinearUnit::Meters:        return 1.0;
        case LinearUnit::Kilometers:    return 1000.0;
        case LinearUnit::Inches:        return 0.0254;
        case LinearUnit::Feet:          return 0.3048;
        case LinearUnit::SurveyFeet:    return kSurveyFootMeters;
        case LinearUnit::Yards:         return 0.9144;
        case LinearUnit::Miles:         return 1609.344;
        case LinearUnit::NauticalMiles: return 1852.0;
        case LinearUnit::Chains:        return 20.1168;
        case LinearUnit::Rods:          return 5.0292;
        case LinearUnit::Links:         return 0.201168;
        case LinearUnit::Fathoms:       return 1.8288;
    }
    return 1.0;
}

double sq_meters_per_area_unit(AreaUnit unit) noexcept {
    switch (unit) {
        case AreaUnit::SquareMillimeters:   return 0.001 * 0.001;
        case AreaUnit::SquareCentimeters:   return 0.01 * 0.01;
        case AreaUnit::SquareMeters:        return 1.0;
        case AreaUnit::SquareKilometers:    return 1000.0 * 1000.0;
        case AreaUnit::SquareInches:        return 0.0254 * 0.0254;
        case AreaUnit::SquareFeet:          return 0.3048 * 0.3048;
        case AreaUnit::SquareSurveyFeet:    return kSurveyFootMeters * kSurveyFootMeters;
        case AreaUnit::SquareYards:         return 0.9144 * 0.9144;
        case AreaUnit::SquareMiles:         return 1609.344 * 1609.344;
        case AreaUnit::SquareNauticalMiles: return 1852.0 * 1852.0;
        case AreaUnit::SquareChains:        return 20.1168 * 20.1168;
        case AreaUnit::SquareRods:          return 5.0292 * 5.0292;
        case AreaUnit::SquareLinks:         return 0.201168 * 0.201168;
        case AreaUnit::SquareFathoms:       return 1.8288 * 1.8288;
        case AreaUnit::Hectares:            return 10000.0;
        case AreaUnit::Acres:               return 4046.8564224;  // 43,560 sq intl ft = 10 sq chains
    }
    return 1.0;
}

std::string_view linear_unit_name(LinearUnit unit) noexcept {
    switch (unit) {
        case LinearUnit::Millimeters:   return "Millimeters";
        case LinearUnit::Centimeters:   return "Centimeters";
        case LinearUnit::Meters:        return "Meters";
        case LinearUnit::Kilometers:    return "Kilometers";
        case LinearUnit::Inches:        return "Inches";
        case LinearUnit::Feet:          return "Feet";
        case LinearUnit::SurveyFeet:    return "Survey feet";
        case LinearUnit::Yards:         return "Yards";
        case LinearUnit::Miles:         return "Miles";
        case LinearUnit::NauticalMiles: return "Nautical miles";
        case LinearUnit::Chains:        return "Chains";
        case LinearUnit::Rods:          return "Rods";
        case LinearUnit::Links:         return "Links";
        case LinearUnit::Fathoms:       return "Fathoms";
    }
    return "Meters";
}

std::string_view area_unit_name(AreaUnit unit) noexcept {
    switch (unit) {
        case AreaUnit::SquareMillimeters:   return "Square millimeters";
        case AreaUnit::SquareCentimeters:   return "Square centimeters";
        case AreaUnit::SquareMeters:        return "Square meters";
        case AreaUnit::SquareKilometers:    return "Square kilometers";
        case AreaUnit::SquareInches:        return "Square inches";
        case AreaUnit::SquareFeet:          return "Square feet";
        case AreaUnit::SquareSurveyFeet:    return "Square survey feet";
        case AreaUnit::SquareYards:         return "Square yards";
        case AreaUnit::SquareMiles:         return "Square miles";
        case AreaUnit::SquareNauticalMiles: return "Square nautical miles";
        case AreaUnit::SquareChains:        return "Square chains";
        case AreaUnit::SquareRods:          return "Square rods";
        case AreaUnit::SquareLinks:         return "Square links";
        case AreaUnit::SquareFathoms:       return "Square fathoms";
        case AreaUnit::Hectares:            return "Hectares";
        case AreaUnit::Acres:               return "Acres";
    }
    return "Square meters";
}

std::optional<LinearUnit> parse_linear_unit(std::string_view name) noexcept {
    const std::string t = normalize_unit_token(name);
    if (t == "mm" || t == "millimeter" || t == "millimeters" || t == "millimetre" || t == "millimetres") return LinearUnit::Millimeters;
    if (t == "cm" || t == "centimeter" || t == "centimeters" || t == "centimetre" || t == "centimetres") return LinearUnit::Centimeters;
    if (t == "m" || t == "meter" || t == "meters" || t == "metre" || t == "metres") return LinearUnit::Meters;
    if (t == "km" || t == "kilometer" || t == "kilometers" || t == "kilometre" || t == "kilometres") return LinearUnit::Kilometers;
    if (t == "in" || t == "inch" || t == "inches") return LinearUnit::Inches;
    if (t == "ft" || t == "foot" || t == "feet") return LinearUnit::Feet;
    if (t == "sft" || t == "ussurveyfoot" || t == "ussurveyfeet" || t == "surveyfoot" || t == "surveyfeet") return LinearUnit::SurveyFeet;
    if (t == "yd" || t == "yard" || t == "yards") return LinearUnit::Yards;
    if (t == "mi" || t == "mile" || t == "miles" || t == "statutemile" || t == "statutemiles") return LinearUnit::Miles;
    if (t == "nm" || t == "nmi" || t == "nautical" || t == "nauticalmile" || t == "nauticalmiles") return LinearUnit::NauticalMiles;
    if (t == "ch" || t == "chain" || t == "chains") return LinearUnit::Chains;
    if (t == "rd" || t == "rod" || t == "rods") return LinearUnit::Rods;
    if (t == "li" || t == "link" || t == "links") return LinearUnit::Links;
    if (t == "ftm" || t == "fathom" || t == "fathoms") return LinearUnit::Fathoms;
    return std::nullopt;
}

std::optional<AreaUnit> parse_area_unit(std::string_view name) noexcept {
    const std::string t = normalize_unit_token(name);
    if (t == "sqmm" || t == "mm2" || t == "squaremillimeter" || t == "squaremillimeters") return AreaUnit::SquareMillimeters;
    if (t == "sqcm" || t == "cm2" || t == "squarecentimeter" || t == "squarecentimeters") return AreaUnit::SquareCentimeters;
    if (t == "sqm" || t == "m2" || t == "squaremeter" || t == "squaremeters" || t == "squaremetre" || t == "squaremetres") return AreaUnit::SquareMeters;
    if (t == "sqkm" || t == "km2" || t == "squarekilometer" || t == "squarekilometers") return AreaUnit::SquareKilometers;
    if (t == "sqin" || t == "in2" || t == "squareinch" || t == "squareinches") return AreaUnit::SquareInches;
    if (t == "sqft" || t == "ft2" || t == "squarefoot" || t == "squarefeet") return AreaUnit::SquareFeet;
    if (t == "sqsft" || t == "squaresurveyfoot" || t == "squaresurveyfeet" || t == "squareussurveyfeet") return AreaUnit::SquareSurveyFeet;
    if (t == "sqyd" || t == "yd2" || t == "squareyard" || t == "squareyards") return AreaUnit::SquareYards;
    if (t == "sqmi" || t == "mi2" || t == "squaremile" || t == "squaremiles") return AreaUnit::SquareMiles;
    if (t == "sqnm" || t == "sqnmi" || t == "squarenautical" || t == "squarenauticalmile" || t == "squarenauticalmiles") return AreaUnit::SquareNauticalMiles;
    if (t == "sqch" || t == "squarechain" || t == "squarechains") return AreaUnit::SquareChains;
    if (t == "sqrd" || t == "squarerod" || t == "squarerods") return AreaUnit::SquareRods;
    if (t == "sqli" || t == "squarelink" || t == "squarelinks") return AreaUnit::SquareLinks;
    if (t == "sqftm" || t == "squarefathom" || t == "squarefathoms") return AreaUnit::SquareFathoms;
    if (t == "ha" || t == "hectare" || t == "hectares") return AreaUnit::Hectares;
    if (t == "ac" || t == "acre" || t == "acres") return AreaUnit::Acres;
    return std::nullopt;
}

Result<double> convert_linear(double value, LinearUnit from, LinearUnit to) noexcept {
    if (!std::isfinite(value)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "value must be finite");
    }
    return value * (meters_per_linear_unit(from) / meters_per_linear_unit(to));
}

Result<double> convert_area(double value, AreaUnit from, AreaUnit to) noexcept {
    if (!std::isfinite(value)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "value must be finite");
    }
    return value * (sq_meters_per_area_unit(from) / sq_meters_per_area_unit(to));
}

bool allows_planar_measurement(const MeasureCrsContext& crs) noexcept {
    if (crs.space == MeasureSpace::Page) return true;
    return !crs.is_spherical;
}

// =============================================================================
//  Ellipsoidal Geodesic Measurement (Vincenty Inverse + Authalic Excess Area)
// =============================================================================

Result<GeodesicInverseResult> geodesic_inverse(double lon1_deg, double lat1_deg,
                                               double lon2_deg, double lat2_deg,
                                               double semi_major_a,
                                               double inverse_flattening) {
    if (auto ok = validate_ellipsoid(semi_major_a, inverse_flattening); !ok) return ok.error();
    if (!std::isfinite(lon1_deg) || !std::isfinite(lat1_deg) ||
        !std::isfinite(lon2_deg) || !std::isfinite(lat2_deg)) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "geodesic coordinates must be finite");
    }
    if (std::fabs(lat1_deg) > 90.0 + 1e-12 || std::fabs(lat2_deg) > 90.0 + 1e-12) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "geodesic latitude must be in [-90, 90] degrees");
    }

    const double phi1 = std::clamp(lat1_deg, -90.0, 90.0) * kDegToRad;
    const double phi2 = std::clamp(lat2_deg, -90.0, 90.0) * kDegToRad;
    const double L = wrap_rad_pi((lon2_deg - lon1_deg) * kDegToRad);

    if (std::fabs(phi1 - phi2) < 1e-15 && std::fabs(L) < 1e-15) {
        return GeodesicInverseResult{0.0, 0.0, 0.0};
    }

    auto spherical_fallback = [&]() -> GeodesicInverseResult {
        const double sp1 = std::sin(phi1), cp1 = std::cos(phi1);
        const double sp2 = std::sin(phi2), cp2 = std::cos(phi2);
        const double sL = std::sin(L), cL = std::cos(L);
        const double y = std::hypot(cp2 * sL, cp1 * sp2 - sp1 * cp2 * cL);
        const double x = sp1 * sp2 + cp1 * cp2 * cL;
        const double sigma = std::atan2(y, x);
        const double az1 = std::atan2(cp2 * sL, cp1 * sp2 - sp1 * cp2 * cL);
        const double az2 = std::atan2(cp1 * sL, -sp1 * cp2 + cp1 * sp2 * cL);
        const double f = (inverse_flattening > 0.0) ? (1.0 / inverse_flattening) : 0.0;
        const double r_mean = semi_major_a * (1.0 - f / 3.0);
        return GeodesicInverseResult{
            r_mean * sigma,
            wrap_deg_360(az1 * kRadToDeg),
            wrap_deg_360(az2 * kRadToDeg),
        };
    };

    if (inverse_flattening == 0.0) {
        return spherical_fallback();
    }

    const double a = semi_major_a;
    const double f = 1.0 / inverse_flattening;
    const double b = a * (1.0 - f);
    const double U1 = std::atan((1.0 - f) * std::tan(phi1));
    const double U2 = std::atan((1.0 - f) * std::tan(phi2));
    const double sinU1 = std::sin(U1), cosU1 = std::cos(U1);
    const double sinU2 = std::sin(U2), cosU2 = std::cos(U2);

    double lam = L;
    double sin_sigma = 0.0, cos_sigma = 0.0, sigma = 0.0;
    double sin_alpha = 0.0, cos2_alpha = 0.0, cos2_sigma_m = 0.0;
    bool converged = false;

    for (int iter = 0; iter < 200; ++iter) {
        const double sin_lam = std::sin(lam);
        const double cos_lam = std::cos(lam);
        const double t1 = cosU2 * sin_lam;
        const double t2 = cosU1 * sinU2 - sinU1 * cosU2 * cos_lam;
        sin_sigma = std::hypot(t1, t2);
        if (sin_sigma == 0.0) {
            return GeodesicInverseResult{0.0, 0.0, 0.0};
        }
        cos_sigma = sinU1 * sinU2 + cosU1 * cosU2 * cos_lam;
        sigma = std::atan2(sin_sigma, cos_sigma);
        sin_alpha = (cosU1 * cosU2 * sin_lam) / sin_sigma;
        cos2_alpha = 1.0 - sin_alpha * sin_alpha;
        cos2_sigma_m = (cos2_alpha > 1e-18) ? (cos_sigma - 2.0 * sinU1 * sinU2 / cos2_alpha) : 0.0;
        const double C = (f / 16.0) * cos2_alpha * (4.0 + f * (4.0 - 3.0 * cos2_alpha));
        const double lam_prev = lam;
        lam = L + (1.0 - C) * f * sin_alpha *
                      (sigma + C * sin_sigma *
                                   (cos2_sigma_m +
                                    C * cos_sigma * (-1.0 + 2.0 * cos2_sigma_m * cos2_sigma_m)));
        if (std::fabs(lam - lam_prev) < 1e-12) {
            converged = true;
            break;
        }
    }

    if (!converged) {
        return spherical_fallback();
    }

    const double u2 = cos2_alpha * (a * a - b * b) / (b * b);
    const double A = 1.0 + (u2 / 16384.0) * (4096.0 + u2 * (-768.0 + u2 * (320.0 - 175.0 * u2)));
    const double B = (u2 / 1024.0) * (256.0 + u2 * (-128.0 + u2 * (74.0 - 47.0 * u2)));
    const double delta_sigma =
        B * sin_sigma *
        (cos2_sigma_m +
         (B / 4.0) * (cos_sigma * (-1.0 + 2.0 * cos2_sigma_m * cos2_sigma_m) -
                      (B / 6.0) * cos2_sigma_m * (-3.0 + 4.0 * sin_sigma * sin_sigma) *
                          (-3.0 + 4.0 * cos2_sigma_m * cos2_sigma_m)));

    const double s = b * A * (sigma - delta_sigma);
    const double az1 = std::atan2(cosU2 * std::sin(lam),
                                  cosU1 * sinU2 - sinU1 * cosU2 * std::cos(lam));
    const double az2 = std::atan2(cosU1 * std::sin(lam),
                                  -sinU1 * cosU2 + cosU1 * sinU2 * std::cos(lam));
    return GeodesicInverseResult{
        s,
        wrap_deg_360(az1 * kRadToDeg),
        wrap_deg_360(az2 * kRadToDeg),
    };
}

Result<PolylineMeasureResult> measure_geodesic_polyline(const PolylineFeature& polyline,
                                                        LinearUnit linear_unit,
                                                        double semi_major_a,
                                                        double inverse_flattening) {
    if (auto ok = validate_ellipsoid(semi_major_a, inverse_flattening); !ok) return ok.error();
    if (polyline.vertices.size() < 2) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline must have >= 2 vertices");
    }
    if (!vertices_finite_2d(polyline.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline has non-finite coordinates");
    }

    const double to_unit = 1.0 / meters_per_linear_unit(linear_unit);
    PolylineMeasureResult res;
    res.vertex_count = polyline.vertices.size();
    res.segment_lengths.reserve(polyline.vertices.size() - 1);

    double total = 0.0;
    for (std::size_t i = 0; i + 1 < polyline.vertices.size(); ++i) {
        auto inv = geodesic_inverse(polyline.vertices[i].x, polyline.vertices[i].y,
                                    polyline.vertices[i + 1].x, polyline.vertices[i + 1].y,
                                    semi_major_a, inverse_flattening);
        if (!inv) return inv.error();
        const double seg = inv->distance_m * to_unit;
        res.segment_lengths.push_back(seg);
        total += seg;
        if (i + 2 == polyline.vertices.size()) {
            res.last_segment_length = seg;
            res.last_segment_azimuth_deg = inv->azimuth1_deg;
        }
    }
    res.total_length = total;
    return res;
}

Result<PolygonMeasureResult> measure_geodesic_polygon(const PolygonFeature& outer_ring,
                                                      std::span<const PolygonFeature> holes,
                                                      LinearUnit linear_unit,
                                                      AreaUnit area_unit,
                                                      double semi_major_a,
                                                      double inverse_flattening) {
    if (auto ok = validate_ellipsoid(semi_major_a, inverse_flattening); !ok) return ok.error();
    if (outer_ring.vertices.size() < 3) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon must have >= 3 vertices");
    }
    if (!vertices_finite_2d(outer_ring.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon has non-finite coordinates");
    }
    for (const auto& h : holes) {
        if (h.vertices.size() < 3 || !vertices_finite_2d(h.vertices)) {
            return gs::core::make_error(ErrorCode::InvalidArgument, "invalid hole ring");
        }
    }

    const double to_lin = 1.0 / meters_per_linear_unit(linear_unit);
    const double to_area = 1.0 / sq_meters_per_area_unit(area_unit);

    PolygonMeasureResult res;
    res.ring_count = 1 + holes.size();
    res.vertex_count = outer_ring.vertices.size();
    res.outer_segment_lengths.reserve(outer_ring.vertices.size());

    double perim_m = 0.0;
    for (std::size_t i = 0; i < outer_ring.vertices.size(); ++i) {
        const std::size_t j = (i + 1) % outer_ring.vertices.size();
        auto inv = geodesic_inverse(outer_ring.vertices[i].x, outer_ring.vertices[i].y,
                                    outer_ring.vertices[j].x, outer_ring.vertices[j].y,
                                    semi_major_a, inverse_flattening);
        if (!inv) return inv.error();
        res.outer_segment_lengths.push_back(inv->distance_m * to_lin);
        perim_m += inv->distance_m;
    }

    double net_area_m2 = geodesic_ring_area_m2(outer_ring.vertices, semi_major_a, inverse_flattening);
    double outer_sa = 0.0;
    Point2D outer_c{};
    ring_area_centroid(outer_ring.vertices, outer_sa, outer_c);

    for (const auto& h : holes) {
        res.vertex_count += h.vertices.size();
        for (std::size_t i = 0; i < h.vertices.size(); ++i) {
            const std::size_t j = (i + 1) % h.vertices.size();
            auto inv = geodesic_inverse(h.vertices[i].x, h.vertices[i].y,
                                        h.vertices[j].x, h.vertices[j].y,
                                        semi_major_a, inverse_flattening);
            if (!inv) return inv.error();
            perim_m += inv->distance_m;
        }
        net_area_m2 -= geodesic_ring_area_m2(h.vertices, semi_major_a, inverse_flattening);
    }

    if (net_area_m2 < 0.0) net_area_m2 = 0.0;
    res.total_perimeter = perim_m * to_lin;
    res.enclosed_area = net_area_m2 * to_area;
    res.centroid = outer_c;
    return res;
}

// =============================================================================
//  Planar Measure Tool (Ch. 25)
// =============================================================================

Result<PolylineMeasureResult> measure_polyline(const PolylineFeature& polyline,
                                               const MeasureCrsContext& crs,
                                               LinearUnit linear_unit) {
    if (auto ok = validate_crs(crs, true); !ok) return ok.error();
    if (uses_geodesic(crs)) {
        return measure_geodesic_polyline(polyline, linear_unit,
                                         crs.semi_major_a, crs.inverse_flattening);
    }
    if (polyline.vertices.size() < 2) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline must have >= 2 vertices");
    }
    if (!vertices_finite_2d(polyline.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline has non-finite coordinates");
    }

    const double scale = crs.source_unit_to_meter / meters_per_linear_unit(linear_unit);
    PolylineMeasureResult res;
    res.vertex_count = polyline.vertices.size();
    res.segment_lengths.reserve(polyline.vertices.size() - 1);

    double total = 0.0;
    for (std::size_t i = 0; i + 1 < polyline.vertices.size(); ++i) {
        const double dx = polyline.vertices[i + 1].x - polyline.vertices[i].x;
        const double dy = polyline.vertices[i + 1].y - polyline.vertices[i].y;
        const double seg = std::hypot(dx, dy) * scale;
        res.segment_lengths.push_back(seg);
        total += seg;
        if (i + 2 == polyline.vertices.size()) {
            res.last_segment_length = seg;
            double az = std::atan2(dx, dy) * kRadToDeg;
            if (az < 0.0) az += 360.0;
            res.last_segment_azimuth_deg = az;
        }
    }
    res.total_length = total;
    return res;
}

Result<PolygonMeasureResult> measure_polygon(const PolygonFeature& outer_ring,
                                             std::span<const PolygonFeature> holes,
                                             const MeasureCrsContext& crs,
                                             LinearUnit linear_unit,
                                             AreaUnit area_unit) {
    if (auto ok = validate_crs(crs, true); !ok) return ok.error();
    if (uses_geodesic(crs)) {
        return measure_geodesic_polygon(outer_ring, holes, linear_unit, area_unit,
                                        crs.semi_major_a, crs.inverse_flattening);
    }
    if (outer_ring.vertices.size() < 3) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon must have >= 3 vertices");
    }
    if (!vertices_finite_2d(outer_ring.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon has non-finite coordinates");
    }
    for (const auto& h : holes) {
        if (h.vertices.size() < 3 || !vertices_finite_2d(h.vertices)) {
            return gs::core::make_error(ErrorCode::InvalidArgument, "invalid hole ring");
        }
    }

    const double lin_scale = crs.source_unit_to_meter / meters_per_linear_unit(linear_unit);
    const double area_scale =
        (crs.source_unit_to_meter * crs.source_unit_to_meter) / sq_meters_per_area_unit(area_unit);

    PolygonMeasureResult res;
    res.ring_count = 1 + holes.size();
    res.vertex_count = outer_ring.vertices.size();
    res.outer_segment_lengths.reserve(outer_ring.vertices.size());

    double perim_raw = 0.0;
    for (std::size_t i = 0; i < outer_ring.vertices.size(); ++i) {
        const std::size_t j = (i + 1) % outer_ring.vertices.size();
        const double d = std::hypot(outer_ring.vertices[j].x - outer_ring.vertices[i].x,
                                    outer_ring.vertices[j].y - outer_ring.vertices[i].y);
        res.outer_segment_lengths.push_back(d * lin_scale);
        perim_raw += d;
    }

    double outer_sa = 0.0;
    Point2D outer_c{};
    ring_area_centroid(outer_ring.vertices, outer_sa, outer_c);
    double net_area_raw = std::fabs(outer_sa);
    double wx = outer_c.x * net_area_raw;
    double wy = outer_c.y * net_area_raw;

    for (const auto& h : holes) {
        res.vertex_count += h.vertices.size();
        perim_raw += h.perimeter();
        double hsa = 0.0;
        Point2D hc{};
        ring_area_centroid(h.vertices, hsa, hc);
        const double ha = std::fabs(hsa);
        net_area_raw -= ha;
        wx -= hc.x * ha;
        wy -= hc.y * ha;
    }

    if (net_area_raw < 0.0) net_area_raw = 0.0;
    res.total_perimeter = perim_raw * lin_scale;
    res.enclosed_area = net_area_raw * area_scale;
    res.centroid = (net_area_raw > 1e-18) ? Point2D{wx / net_area_raw, wy / net_area_raw} : outer_c;
    return res;
}

// =============================================================================
//  Geometry Attributes Engine (Ch. 26)
// =============================================================================

Result<std::vector<std::string>> add_geometry_attributes(PointFeature& point,
                                                         const GeometryAttributeOptions& opts) {
    if (!std::isfinite(point.position.x) || !std::isfinite(point.position.y)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "point coordinates are non-finite");
    }
    const bool wants_planar = opts.flags.area || opts.flags.length || opts.flags.perimeter;
    if (auto ok = validate_crs(opts.crs, wants_planar); !ok) return ok.error();

    std::vector<std::string> added;
    if (opts.flags.position_x) {
        added.push_back(insert_numeric_unique(point.attributes, "Position X", point.position.x));
    }
    if (opts.flags.position_y) {
        added.push_back(insert_numeric_unique(point.attributes, "Position Y", point.position.y));
    }
    if (opts.flags.vertices) {
        added.push_back(insert_numeric_unique(point.attributes, "Vertices", 1.0));
    }
    return added;
}

Result<std::vector<std::string>> add_geometry_attributes(PolylineFeature& polyline,
                                                         const GeometryAttributeOptions& opts) {
    if (polyline.vertices.size() < 2 || !vertices_finite_2d(polyline.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "invalid polyline");
    }
    const bool wants_planar = opts.flags.length || opts.flags.area || opts.flags.perimeter;
    if (auto ok = validate_crs(opts.crs, wants_planar); !ok) return ok.error();

    std::vector<std::string> added;
    if (opts.flags.length) {
        auto m = measure_polyline(polyline, opts.crs, opts.length_unit);
        if (!m) return m.error();
        const std::string name = "Length (" + std::string(linear_unit_name(opts.length_unit)) + ")";
        added.push_back(insert_numeric_unique(polyline.attributes, name, m->total_length));
    }
    if (opts.flags.position_x || opts.flags.position_y) {
        // Bounding-box center / vertex mean for polyline position
        double sx = 0.0, sy = 0.0;
        for (const auto& v : polyline.vertices) { sx += v.x; sy += v.y; }
        const double inv = 1.0 / static_cast<double>(polyline.vertices.size());
        if (opts.flags.position_x) {
            added.push_back(insert_numeric_unique(polyline.attributes, "Position X", sx * inv));
        }
        if (opts.flags.position_y) {
            added.push_back(insert_numeric_unique(polyline.attributes, "Position Y", sy * inv));
        }
    }
    if (opts.flags.vertices) {
        added.push_back(insert_numeric_unique(polyline.attributes, "Vertices",
                                              static_cast<double>(polyline.vertices.size())));
    }
    return added;
}

Result<std::vector<std::string>> add_geometry_attributes(PolygonFeature& polygon,
                                                         const GeometryAttributeOptions& opts,
                                                         std::span<const PolygonFeature> holes) {
    if (polygon.vertices.size() < 3 || !vertices_finite_2d(polygon.vertices)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "invalid polygon");
    }
    const bool wants_planar = opts.flags.area || opts.flags.perimeter || opts.flags.length;
    if (auto ok = validate_crs(opts.crs, wants_planar); !ok) return ok.error();

    std::vector<std::string> added;
    PolygonMeasureResult m;
    if (opts.flags.area || opts.flags.perimeter) {
        auto mr = measure_polygon(polygon, holes, opts.crs, opts.length_unit, opts.area_unit);
        if (!mr) return mr.error();
        m = std::move(*mr);
    } else {
        double sa = 0.0;
        ring_area_centroid(polygon.vertices, sa, m.centroid);
        m.ring_count = 1 + holes.size();
        m.vertex_count = polygon.vertices.size();
        for (const auto& h : holes) m.vertex_count += h.vertices.size();
    }

    if (opts.flags.area) {
        const std::string name = "Area (" + std::string(area_unit_name(opts.area_unit)) + ")";
        added.push_back(insert_numeric_unique(polygon.attributes, name, m.enclosed_area));
    }
    if (opts.flags.perimeter) {
        const std::string name = "Perimeter (" + std::string(linear_unit_name(opts.length_unit)) + ")";
        added.push_back(insert_numeric_unique(polygon.attributes, name, m.total_perimeter));
    }
    if (opts.flags.position_x) {
        added.push_back(insert_numeric_unique(polygon.attributes, "Position X", m.centroid.x));
    }
    if (opts.flags.position_y) {
        added.push_back(insert_numeric_unique(polygon.attributes, "Position Y", m.centroid.y));
    }
    if (opts.flags.rings) {
        added.push_back(insert_numeric_unique(polygon.attributes, "Rings",
                                              static_cast<double>(m.ring_count)));
    }
    if (opts.flags.vertices) {
        added.push_back(insert_numeric_unique(polygon.attributes, "Vertices",
                                              static_cast<double>(m.vertex_count)));
    }
    return added;
}

}  // namespace gs::geom
