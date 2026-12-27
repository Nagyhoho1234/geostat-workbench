#pragma once
// =============================================================================
//  gs_crs/custom_crs.hpp — Custom Ellipsoid, Prime Meridian, Datum Shifts
//  (Molodensky 3-param, Bursa-Wolfe 7-param, NTv2 .GSB) & Linear Units
//  (Task T-017, Spec Ch. 27 "Coordinate Systems").
// =============================================================================

#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gs::crs {

// --- Linear units ------------------------------------------------------------
enum class LinearUnit : uint8_t {
    Meters = 0,
    InternationalFeet,
    USSurveyFeet,
    Kilometers,
    StatuteMiles,
    Custom
};

[[nodiscard]] double linear_unit_to_meters(LinearUnit unit,
                                           double custom_scale = 1.0) noexcept;
[[nodiscard]] std::string_view linear_unit_name(LinearUnit unit) noexcept;

// --- Reference Ellipsoid -----------------------------------------------------
struct Ellipsoid {
    std::string name{"WGS 84"};
    double semi_major_a{6378137.0};           // meters (must be > 0)
    // Inverse flattening (1/f). Set to 0.0 for a perfect sphere (b == a).
    double inverse_flattening{298.257223563};

    [[nodiscard]] bool is_sphere() const noexcept { return inverse_flattening == 0.0; }
    [[nodiscard]] double flattening() const noexcept {
        return inverse_flattening > 0.0 ? (1.0 / inverse_flattening) : 0.0;
    }
    [[nodiscard]] double semi_minor_b() const noexcept {
        return semi_major_a * (1.0 - flattening());
    }
    [[nodiscard]] double eccentricity_sq() const noexcept {
        const double f = flattening();
        return f * (2.0 - f);
    }

    [[nodiscard]] static Ellipsoid wgs84();
    [[nodiscard]] static Ellipsoid grs80();
    [[nodiscard]] static Ellipsoid clarke1866();
    [[nodiscard]] static Ellipsoid bessel1841();
    [[nodiscard]] static Ellipsoid airy1830();
    [[nodiscard]] static Ellipsoid international1924();
    [[nodiscard]] static Ellipsoid sphere(double radius_m = 6371000.0);
};

// --- Prime Meridian ----------------------------------------------------------
struct PrimeMeridian {
    std::string name{"Greenwich"};
    double longitude_deg{0.0};  // degrees east of Greenwich

    [[nodiscard]] static PrimeMeridian greenwich();
    [[nodiscard]] static PrimeMeridian paris();
    [[nodiscard]] static PrimeMeridian rome();
    [[nodiscard]] static PrimeMeridian ferro();
};

// --- Datum Shift Methods -----------------------------------------------------
enum class DatumShiftMethod : uint8_t {
    None = 0,            // WGS84 / identity
    Molodensky3Param,    // dx, dy, dz (meters)
    BursaWolfe7Param,    // dx, dy, dz (m), rx, ry, rz (arcsec), ds_ppm (ppm)
    Ntv2GridShift        // NTv2 binary .GSB grid shift file
};

// Rotation sign convention for 7-parameter Bursa-Wolfe / Helmert transforms.
// PROJ +towgs84 uses PositionVector (EPSG:9606); CoordinateFrame (EPSG:9607)
// uses opposite rotation signs.
enum class HelmertConvention : uint8_t {
    PositionVector = 0,  // EPSG:9606 (PROJ +towgs84 native)
    CoordinateFrame = 1  // EPSG:9607 (negates rx, ry, rz for PROJ)
};

struct CustomDatum {
    std::string name{"WGS 84"};
    Ellipsoid ellipsoid{Ellipsoid::wgs84()};
    PrimeMeridian prime_meridian{PrimeMeridian::greenwich()};
    DatumShiftMethod method{DatumShiftMethod::None};

    // Translations (meters)
    double dx{0.0}, dy{0.0}, dz{0.0};
    // Rotations (arc-seconds) & scale (ppm) for BursaWolfe7Param
    double rx_arcsec{0.0}, ry_arcsec{0.0}, rz_arcsec{0.0};
    double ds_ppm{0.0};
    HelmertConvention convention{HelmertConvention::PositionVector};

    // Path to binary NTv2 .GSB grid shift file (when method == Ntv2GridShift)
    std::string ntv2_gsb_path;

    [[nodiscard]] static CustomDatum wgs84();
    [[nodiscard]] static CustomDatum nad83();
    [[nodiscard]] static CustomDatum nad27_molodensky();
    [[nodiscard]] static CustomDatum osgb36_bursa_wolfe();
    [[nodiscard]] static CustomDatum nzgd49();
};

// Validate datum parameters and build PROJ ellipsoid/pm/datum terms.
[[nodiscard]] core::Result<std::string> build_datum_proj_terms(const CustomDatum& datum);

// --- Analytical Datum Reference Math (for independent verification < 1e-6 m) -

struct GeoCoord {
    double lon_deg{0.0};
    double lat_deg{0.0};
    double h_m{0.0};
};

// Standard Molodensky 3-parameter geographic datum shift (source -> target).
[[nodiscard]] core::Result<GeoCoord> molodensky_shift(const GeoCoord& src,
                                                      const Ellipsoid& src_ellip,
                                                      const Ellipsoid& dst_ellip,
                                                      double dx, double dy, double dz);

// Geodetic (lon, lat, h) <-> ECEF Cartesian (X, Y, Z) in meters.
[[nodiscard]] core::Point3D geodetic_to_ecef(const GeoCoord& g, const Ellipsoid& e) noexcept;
[[nodiscard]] GeoCoord ecef_to_geodetic(const core::Point3D& xyz, const Ellipsoid& e) noexcept;

// Exact 7-parameter Bursa-Wolfe / Helmert geocentric transform (source -> WGS84).
[[nodiscard]] core::Point3D bursa_wolfe_to_wgs84(const core::Point3D& src_xyz,
                                                 const CustomDatum& datum) noexcept;

// --- Binary NTv2 (.GSB) Grid Shift Codec & Inspector -------------------------
// Conforms to the official Canadian NTv2 v2 binary format (little-endian,
// 11 overview records + 11 subgrid records + rows*cols*4 float32 values + END).
// Note: NTv2 longitudes are positive WEST in arc-seconds.
struct Ntv2SubgridSpec {
    std::string name{"SUBGRID1"};
    double s_lat_deg{0.0};
    double n_lat_deg{1.0};
    double e_lon_deg{0.0};  // standard east-positive degrees (converted to west-positive in file)
    double w_lon_deg{-1.0}; // standard east-positive degrees (w_lon_deg < e_lon_deg)
    double lat_inc_deg{0.5};
    double lon_inc_deg{0.5};
    // Shift values in arc-seconds: lat_shift (positive North), lon_shift (positive West per NTv2)
    // Indexed row-major from s_lat..n_lat, e_lon..w_lon (east-to-west per NTv2 spec).
    std::vector<float> lat_shift_arcsec;
    std::vector<float> lon_shift_arcsec;
    // Optional NTv2 overview/subgrid metadata (8-char ASCII fields).
    // Empty strings fall back to ellipsoid names / current UTC YYYYMMDD date.
    std::string system_from;
    std::string system_to;
    std::string created_date;
    std::string updated_date;
};

struct Ntv2HeaderInfo {
    uint32_t num_subgrids{0};
    std::string system_from;
    std::string system_to;
    double semi_major_from{0.0};
    double semi_minor_from{0.0};
    double semi_major_to{0.0};
    double semi_minor_to{0.0};
    uint32_t first_subgrid_nodes{0};
};

// Write a valid binary NTv2 .GSB file readable by PROJ 9 (+nadgrids=...).
[[nodiscard]] core::Result<void> write_ntv2_gsb(const std::filesystem::path& path,
                                                const Ntv2SubgridSpec& subgrid,
                                                const Ellipsoid& from_ellip = Ellipsoid::clarke1866(),
                                                const Ellipsoid& to_ellip = Ellipsoid::grs80());

// Inspect an existing binary NTv2 .GSB file header.
[[nodiscard]] core::Result<Ntv2HeaderInfo> inspect_ntv2_gsb(const std::filesystem::path& path);

}  // namespace gs::crs
