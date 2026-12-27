// =============================================================================
//  gs_crs/custom_crs.cpp — Custom Ellipsoid, Prime Meridian, Molodensky,
//  Bursa-Wolfe & NTv2 .GSB implementation (Task T-017).
// =============================================================================

#include "custom_crs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <cstddef>
#include <filesystem>
#include <ostream>
#include <string>
#include <string_view>

namespace gs::crs {

using core::ErrorCode;
using core::Point3D;
using core::Result;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kArcsecToRad = kPi / (180.0 * 3600.0);

[[nodiscard]] std::string fmt_d(double v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15) << v;
    return os.str();
}

[[nodiscard]] std::string current_utc_yyyymmdd() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &now) != 0) return "19700101";
#else
    if (gmtime_r(&now, &utc) == nullptr) return "19700101";
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return std::string(buf, 8);
}

void write_gsb_str_rec(std::ostream& os, const char key[8], std::string_view val) {
    os.write(key, 8);
    char buf[8];
    std::memset(buf, ' ', 8);
    std::memcpy(buf, val.data(), std::min<std::size_t>(8, val.size()));
    os.write(buf, 8);
}

void write_gsb_i32_rec(std::ostream& os, const char key[8], int32_t val) {
    os.write(key, 8);
    os.write(reinterpret_cast<const char*>(&val), 4);
    int32_t pad = 0;
    os.write(reinterpret_cast<const char*>(&pad), 4);
}

void write_gsb_f64_rec(std::ostream& os, const char key[8], double val) {
    os.write(key, 8);
    os.write(reinterpret_cast<const char*>(&val), 8);
}

[[nodiscard]] std::string trim_right_spaces(const char* p, std::size_t n) {
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\0')) --n;
    return std::string(p, n);
}

}  // namespace

// =============================================================================
//  Linear Units
// =============================================================================

double linear_unit_to_meters(LinearUnit unit, double custom_scale) noexcept {
    switch (unit) {
        case LinearUnit::Meters:            return 1.0;
        case LinearUnit::InternationalFeet: return 0.3048;
        case LinearUnit::USSurveyFeet:      return 1200.0 / 3937.0;
        case LinearUnit::Kilometers:        return 1000.0;
        case LinearUnit::StatuteMiles:      return 1609.344;
        case LinearUnit::Custom:            return (std::isfinite(custom_scale) && custom_scale > 0.0) ? custom_scale : 1.0;
    }
    return 1.0;
}

std::string_view linear_unit_name(LinearUnit unit) noexcept {
    switch (unit) {
        case LinearUnit::Meters:            return "m";
        case LinearUnit::InternationalFeet: return "ft";
        case LinearUnit::USSurveyFeet:      return "us-ft";
        case LinearUnit::Kilometers:        return "km";
        case LinearUnit::StatuteMiles:      return "mi";
        case LinearUnit::Custom:            return "custom";
    }
    return "m";
}

// =============================================================================
//  Ellipsoid & Prime Meridian presets
// =============================================================================

Ellipsoid Ellipsoid::wgs84()             { return {"WGS 84", 6378137.0, 298.257223563}; }
Ellipsoid Ellipsoid::grs80()             { return {"GRS 1980", 6378137.0, 298.257222101}; }
Ellipsoid Ellipsoid::clarke1866()        { return {"Clarke 1866", 6378206.4, 294.9786982138982}; }
Ellipsoid Ellipsoid::bessel1841()        { return {"Bessel 1841", 6377397.155, 299.1528128}; }
Ellipsoid Ellipsoid::airy1830()          { return {"Airy 1830", 6377563.396, 299.3249646}; }
Ellipsoid Ellipsoid::international1924() { return {"International 1924", 6378388.0, 297.0}; }
Ellipsoid Ellipsoid::sphere(double r)    { return {"Sphere", r, 0.0}; }

PrimeMeridian PrimeMeridian::greenwich() { return {"Greenwich", 0.0}; }
PrimeMeridian PrimeMeridian::paris()     { return {"Paris", 2.3372291666666667}; }
PrimeMeridian PrimeMeridian::rome()      { return {"Rome", 12.452333333333334}; }
PrimeMeridian PrimeMeridian::ferro()     { return {"Ferro", -17.666666666666668}; }

CustomDatum CustomDatum::wgs84() {
    CustomDatum d;
    d.name = "WGS 84";
    d.ellipsoid = Ellipsoid::wgs84();
    d.method = DatumShiftMethod::None;
    return d;
}

CustomDatum CustomDatum::nad83() {
    CustomDatum d;
    d.name = "NAD83";
    d.ellipsoid = Ellipsoid::grs80();
    d.method = DatumShiftMethod::Molodensky3Param;
    d.dx = 0.0; d.dy = 0.0; d.dz = 0.0;
    return d;
}

CustomDatum CustomDatum::nad27_molodensky() {
    CustomDatum d;
    d.name = "NAD27 (CONUS Molodensky)";
    d.ellipsoid = Ellipsoid::clarke1866();
    d.method = DatumShiftMethod::Molodensky3Param;
    d.dx = -8.0; d.dy = 160.0; d.dz = 176.0;
    return d;
}

CustomDatum CustomDatum::osgb36_bursa_wolfe() {
    CustomDatum d;
    d.name = "OSGB 1936";
    d.ellipsoid = Ellipsoid::airy1830();
    d.method = DatumShiftMethod::BursaWolfe7Param;
    // Standard EPSG:1314 Position Vector parameters (Airy 1830 -> WGS84)
    d.dx = 446.448; d.dy = -125.157; d.dz = 542.060;
    d.rx_arcsec = 0.1502; d.ry_arcsec = 0.2470; d.rz_arcsec = 0.8421;
    d.ds_ppm = -20.4894;
    d.convention = HelmertConvention::PositionVector;
    return d;
}

CustomDatum CustomDatum::nzgd49() {
    CustomDatum d;
    d.name = "NZGD49";
    d.ellipsoid = Ellipsoid::international1924();
    d.method = DatumShiftMethod::BursaWolfe7Param;
    // EPSG:1566 (Position Vector)
    d.dx = 59.47; d.dy = -5.04; d.dz = 187.44;
    d.rx_arcsec = 0.47; d.ry_arcsec = -0.10; d.rz_arcsec = 1.024;
    d.ds_ppm = -4.5993;
    d.convention = HelmertConvention::PositionVector;
    return d;
}

// =============================================================================
//  PROJ Datum Term Builder
// =============================================================================

Result<std::string> build_datum_proj_terms(const CustomDatum& datum) {
    const Ellipsoid& e = datum.ellipsoid;
    if (!std::isfinite(e.semi_major_a) || e.semi_major_a <= 0.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "ellipsoid semi_major_a must be finite and > 0");
    }
    if (!std::isfinite(e.inverse_flattening) || e.inverse_flattening < 0.0 ||
        (e.inverse_flattening > 0.0 && e.inverse_flattening <= 1.0)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "ellipsoid inverse_flattening must be 0 (sphere) or > 1");
    }
    if (!std::isfinite(datum.prime_meridian.longitude_deg) ||
        std::abs(datum.prime_meridian.longitude_deg) > 180.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "prime meridian longitude must be in [-180, 180]");
    }

    std::string out;
    if (e.is_sphere()) {
        out += "+R=" + fmt_d(e.semi_major_a);
    } else {
        out += "+a=" + fmt_d(e.semi_major_a) + " +rf=" + fmt_d(e.inverse_flattening);
    }

    if (datum.prime_meridian.longitude_deg != 0.0) {
        out += " +pm=" + fmt_d(datum.prime_meridian.longitude_deg);
    }

    switch (datum.method) {
        case DatumShiftMethod::None:
            out += " +towgs84=0,0,0";
            break;
        case DatumShiftMethod::Molodensky3Param:
            if (!std::isfinite(datum.dx) || !std::isfinite(datum.dy) || !std::isfinite(datum.dz)) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "Molodensky dx/dy/dz must be finite");
            }
            out += " +towgs84=" + fmt_d(datum.dx) + "," + fmt_d(datum.dy) + "," + fmt_d(datum.dz);
            break;
        case DatumShiftMethod::BursaWolfe7Param: {
            if (!std::isfinite(datum.dx) || !std::isfinite(datum.dy) || !std::isfinite(datum.dz) ||
                !std::isfinite(datum.rx_arcsec) || !std::isfinite(datum.ry_arcsec) ||
                !std::isfinite(datum.rz_arcsec) || !std::isfinite(datum.ds_ppm)) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "Bursa-Wolfe 7 parameters must be finite");
            }
            const double sign = (datum.convention == HelmertConvention::CoordinateFrame) ? -1.0 : 1.0;
            out += " +towgs84=" + fmt_d(datum.dx) + "," + fmt_d(datum.dy) + "," + fmt_d(datum.dz) +
                   "," + fmt_d(sign * datum.rx_arcsec) +
                   "," + fmt_d(sign * datum.ry_arcsec) +
                   "," + fmt_d(sign * datum.rz_arcsec) +
                   "," + fmt_d(datum.ds_ppm);
            break;
        }
        case DatumShiftMethod::Ntv2GridShift: {
            if (datum.ntv2_gsb_path.empty()) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "NTv2 grid shift requires a non-empty .gsb file path");
            }
            if (!std::filesystem::exists(datum.ntv2_gsb_path)) {
                return core::make_error(ErrorCode::FileNotFound,
                                        "NTv2 .gsb file not found", datum.ntv2_gsb_path);
            }
            // Use forward slashes for PROJ cross-platform path parsing.
            std::string clean_path = datum.ntv2_gsb_path;
            std::replace(clean_path.begin(), clean_path.end(), '\\', '/');
            out += " +nadgrids=" + clean_path;
            break;
        }
    }

    return out;
}

// =============================================================================
//  Analytical Reference Datum Math
// =============================================================================

Point3D geodetic_to_ecef(const GeoCoord& g, const Ellipsoid& e) noexcept {
    const double phi = g.lat_deg * kDegToRad;
    const double lam = g.lon_deg * kDegToRad;
    const double sp = std::sin(phi);
    const double cp = std::cos(phi);
    const double e2 = e.eccentricity_sq();
    const double nu = e.semi_major_a / std::sqrt(1.0 - e2 * sp * sp);
    return Point3D{
        (nu + g.h_m) * cp * std::cos(lam),
        (nu + g.h_m) * cp * std::sin(lam),
        (nu * (1.0 - e2) + g.h_m) * sp,
    };
}

GeoCoord ecef_to_geodetic(const Point3D& xyz, const Ellipsoid& e) noexcept {
    const double a = e.semi_major_a;
    const double e2 = e.eccentricity_sq();
    const double p = std::hypot(xyz.x, xyz.y);
    const double lam = std::atan2(xyz.y, xyz.x);
    if (p < 1e-12) {
        const double phi = (xyz.z >= 0.0) ? (0.5 * kPi) : (-0.5 * kPi);
        return GeoCoord{lam * kRadToDeg, phi * kRadToDeg, std::abs(xyz.z) - e.semi_minor_b()};
    }
    double phi = std::atan2(xyz.z, p * (1.0 - e2));
    for (int iter = 0; iter < 12; ++iter) {
        const double sp = std::sin(phi);
        const double nu = a / std::sqrt(1.0 - e2 * sp * sp);
        const double next_phi = std::atan2(xyz.z + e2 * nu * sp, p);
        if (std::abs(next_phi - phi) < 1e-15) {
            phi = next_phi;
            break;
        }
        phi = next_phi;
    }
    const double sp = std::sin(phi);
    const double cp = std::cos(phi);
    const double nu = a / std::sqrt(1.0 - e2 * sp * sp);
    const double h = (std::abs(cp) > 1e-6) ? (p / cp - nu) : (xyz.z / sp - nu * (1.0 - e2));
    return GeoCoord{lam * kRadToDeg, phi * kRadToDeg, h};
}

Result<GeoCoord> molodensky_shift(const GeoCoord& src,
                                  const Ellipsoid& src_ellip,
                                  const Ellipsoid& dst_ellip,
                                  double dx, double dy, double dz) {
    const double phi = src.lat_deg * kDegToRad;
    const double lam = src.lon_deg * kDegToRad;
    const double sp = std::sin(phi);
    const double cp = std::cos(phi);
    const double sl = std::sin(lam);
    const double cl = std::cos(lam);

    const double a = src_ellip.semi_major_a;
    const double f = src_ellip.flattening();
    const double e2 = src_ellip.eccentricity_sq();
    const double da = dst_ellip.semi_major_a - a;
    const double df = dst_ellip.flattening() - f;

    const double bda = 1.0 - f;  // b / a
    const double adb = 1.0 / bda;
    const double w = std::sqrt(1.0 - e2 * sp * sp);
    const double rn = a / w;
    const double rm = a * (1.0 - e2) / (w * w * w);

    const double dphi =
        ((-dx * sp * cl - dy * sp * sl + dz * cp) +
         (da * (rn * e2 * sp * cp) / a) +
         (df * (rm * adb + rn * bda) * sp * cp)) /
        (rm + src.h_m);
    const double dlam = (-dx * sl + dy * cl) / ((rn + src.h_m) * cp);
    const double dh =
        (dx * cp * cl + dy * cp * sl + dz * sp) -
        (da * a / rn) +
        (df * bda * rn * sp * sp);

    return GeoCoord{
        (lam + dlam) * kRadToDeg,
        (phi + dphi) * kRadToDeg,
        src.h_m + dh,
    };
}

Point3D bursa_wolfe_to_wgs84(const Point3D& p, const CustomDatum& datum) noexcept {
    // Position Vector (EPSG:9606 / PROJ +towgs84) linearized 7-parameter Helmert:
    //   [X']   [dx]              [  1  -rz  +ry ] [X]
    //   [Y'] = [dy] + (1 + ds) * [ +rz   1  -rx ] [Y]
    //   [Z']   [dz]              [ -ry  +rx   1 ] [Z]
    const double sgn = (datum.convention == HelmertConvention::CoordinateFrame) ? -1.0 : 1.0;
    const double rx = sgn * datum.rx_arcsec * kArcsecToRad;
    const double ry = sgn * datum.ry_arcsec * kArcsecToRad;
    const double rz = sgn * datum.rz_arcsec * kArcsecToRad;
    const double m = 1.0 + datum.ds_ppm * 1e-6;
    return Point3D{
        datum.dx + m * (p.x - rz * p.y + ry * p.z),
        datum.dy + m * (rz * p.x + p.y - rx * p.z),
        datum.dz + m * (-ry * p.x + rx * p.y + p.z),
    };
}

// =============================================================================
//  NTv2 (.GSB) Binary Grid Shift Writer & Inspector
// =============================================================================

Result<void> write_ntv2_gsb(const std::filesystem::path& path,
                            const Ntv2SubgridSpec& sg,
                            const Ellipsoid& from_ellip,
                            const Ellipsoid& to_ellip) {
    if (sg.n_lat_deg <= sg.s_lat_deg || sg.e_lon_deg <= sg.w_lon_deg ||
        sg.lat_inc_deg <= 0.0 || sg.lon_inc_deg <= 0.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "invalid NTv2 subgrid bounds or increments");
    }

    const int32_t rows = static_cast<int32_t>(
        std::llround((sg.n_lat_deg - sg.s_lat_deg) / sg.lat_inc_deg)) + 1;
    const int32_t cols = static_cast<int32_t>(
        std::llround((sg.e_lon_deg - sg.w_lon_deg) / sg.lon_inc_deg)) + 1;
    const std::size_t gs_count = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
    if (rows < 2 || cols < 2 ||
        sg.lat_shift_arcsec.size() != gs_count ||
        sg.lon_shift_arcsec.size() != gs_count) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "NTv2 shift array size does not match subgrid dimensions");
    }

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::make_error(ErrorCode::FileNotFound,
                                "cannot open NTv2 .gsb file for writing", path.string());
    }

    const std::string sys_from = !sg.system_from.empty()
                                     ? sg.system_from
                                     : (!from_ellip.name.empty() ? from_ellip.name : std::string("FROM"));
    const std::string sys_to = !sg.system_to.empty()
                                   ? sg.system_to
                                   : (!to_ellip.name.empty() ? to_ellip.name : std::string("TO"));
    const std::string created = !sg.created_date.empty() ? sg.created_date : current_utc_yyyymmdd();
    const std::string updated = !sg.updated_date.empty() ? sg.updated_date : created;

    // 11 Overview header records (176 bytes)
    write_gsb_i32_rec(ofs, "NUM_OREC", 11);
    write_gsb_i32_rec(ofs, "NUM_SREC", 11);
    write_gsb_i32_rec(ofs, "NUM_FILE", 1);
    write_gsb_str_rec(ofs, "GS_TYPE ", "SECONDS");
    write_gsb_str_rec(ofs, "VERSION ", "NTv2.0");
    write_gsb_str_rec(ofs, "SYSTEM_F", sys_from);
    write_gsb_str_rec(ofs, "SYSTEM_T", sys_to);
    write_gsb_f64_rec(ofs, "MAJOR_F ", from_ellip.semi_major_a);
    write_gsb_f64_rec(ofs, "MINOR_F ", from_ellip.semi_minor_b());
    write_gsb_f64_rec(ofs, "MAJOR_T ", to_ellip.semi_major_a);
    write_gsb_f64_rec(ofs, "MINOR_T ", to_ellip.semi_minor_b());

    // 11 Subgrid header records (176 bytes).
    // NTv2 stores longitudes positive WEST in arc-seconds: E_LONG < W_LONG!
    const double s_lat_sec = sg.s_lat_deg * 3600.0;
    const double n_lat_sec = sg.n_lat_deg * 3600.0;
    const double e_lon_west_sec = -sg.e_lon_deg * 3600.0;
    const double w_lon_west_sec = -sg.w_lon_deg * 3600.0;
    const double lat_inc_sec = sg.lat_inc_deg * 3600.0;
    const double lon_inc_sec = sg.lon_inc_deg * 3600.0;

    write_gsb_str_rec(ofs, "SUB_NAME", sg.name);
    write_gsb_str_rec(ofs, "PARENT  ", "NONE");
    write_gsb_str_rec(ofs, "CREATED ", created);
    write_gsb_str_rec(ofs, "UPDATED ", updated);
    write_gsb_f64_rec(ofs, "S_LAT   ", s_lat_sec);
    write_gsb_f64_rec(ofs, "N_LAT   ", n_lat_sec);
    write_gsb_f64_rec(ofs, "E_LONG  ", e_lon_west_sec);
    write_gsb_f64_rec(ofs, "W_LONG  ", w_lon_west_sec);
    write_gsb_f64_rec(ofs, "LAT_INC ", lat_inc_sec);
    write_gsb_f64_rec(ofs, "LONG_INC", lon_inc_sec);
    write_gsb_i32_rec(ofs, "GS_COUNT", static_cast<int32_t>(gs_count));

    // Grid shift nodes: 4 x float32 per node (lat_shift, lon_shift, lat_acc, lon_acc)
    for (std::size_t i = 0; i < gs_count; ++i) {
        const float rec[4] = {sg.lat_shift_arcsec[i], sg.lon_shift_arcsec[i], 0.0f, 0.0f};
        ofs.write(reinterpret_cast<const char*>(rec), sizeof(rec));
    }

    // End sentinel record (16 bytes)
    write_gsb_str_rec(ofs, "END     ", "        ");

    if (!ofs.good()) {
        return core::make_error(ErrorCode::ParseError, "failed writing NTv2 .gsb file");
    }
    return core::ok_result();
}

Result<Ntv2HeaderInfo> inspect_ntv2_gsb(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return core::make_error(ErrorCode::FileNotFound,
                                "cannot open NTv2 .gsb file", path.string());
    }

    char hdr[11 * 16];
    ifs.read(hdr, sizeof(hdr));
    if (ifs.gcount() != static_cast<std::streamsize>(sizeof(hdr))) {
        return core::make_error(ErrorCode::ParseError, "truncated NTv2 overview header");
    }
    if (std::memcmp(hdr, "NUM_OREC", 8) != 0) {
        return core::make_error(ErrorCode::UnsupportedFormat, "not an NTv2 .gsb file");
    }

    Ntv2HeaderInfo info;
    auto read_i32 = [](const char* p) -> uint32_t {
        int32_t v = 0;
        std::memcpy(&v, p, 4);
        return v > 0 ? static_cast<uint32_t>(v) : 0u;
    };
    auto read_f64 = [](const char* p) -> double {
        double v = 0.0;
        std::memcpy(&v, p, 8);
        return v;
    };

    for (int i = 0; i < 11; ++i) {
        const char* rec = hdr + i * 16;
        const std::string key = trim_right_spaces(rec, 8);
        if (key == "NUM_FILE")      info.num_subgrids = read_i32(rec + 8);
        else if (key == "SYSTEM_F") info.system_from = trim_right_spaces(rec + 8, 8);
        else if (key == "SYSTEM_T") info.system_to = trim_right_spaces(rec + 8, 8);
        else if (key == "MAJOR_F")  info.semi_major_from = read_f64(rec + 8);
        else if (key == "MINOR_F")  info.semi_minor_from = read_f64(rec + 8);
        else if (key == "MAJOR_T")  info.semi_major_to = read_f64(rec + 8);
        else if (key == "MINOR_T")  info.semi_minor_to = read_f64(rec + 8);
    }

    if (info.num_subgrids > 0) {
        char shdr[11 * 16];
        ifs.read(shdr, sizeof(shdr));
        if (ifs.gcount() == static_cast<std::streamsize>(sizeof(shdr))) {
            for (int i = 0; i < 11; ++i) {
                const char* rec = shdr + i * 16;
                if (trim_right_spaces(rec, 8) == "GS_COUNT") {
                    info.first_subgrid_nodes = read_i32(rec + 8);
                }
            }
        }
    }

    return info;
}

}  // namespace gs::crs
