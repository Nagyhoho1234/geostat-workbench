#pragma once
// =============================================================================
//  gs_crs/projections.hpp — All 28 Chapter 27 Projections (+ Geographic)
//  built on PROJ 9.9 C API + native Robinson-Sterling (Task T-017).
//
//  Supported Projections (Spec Ch. 27 "Supported Projections"):
//    1.  Albers Equal Area Conic          15. Miller Cylindrical
//    2.  Azimuthal Equidistant            16. Mollweide
//    3.  Bonne                            17. New Zealand Map Grid (NZMG)
//    4.  Cassini                          18. Oblique Mercator
//    5.  Eckert IV                        19. Orthographic
//    6.  Eckert VI                        20. Polyconic
//    7.  Equidistant Conic                21. Robinson
//    8.  Equidistant Cylindrical          22. Robinson-Sterling
//    9.  Gnomonic                         23. Sinusoidal
//   10.  Hotine Oblique Mercator (1-Pt)   24. State Plane (NAD27/NAD83)
//   11.  Hotine Oblique Mercator (2-Pt)   25. Stereographic
//   12.  Lambert Azimuthal Equal Area     26. Transverse Mercator
//   13.  Lambert Conformal Conic (1/2SP)  27. Universal Transverse Mercator (UTM)
//   14.  Mercator                         28. Van der Grinten
//   (+ Geographic Lat/Lon)
// =============================================================================

#include "custom_crs.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <cstddef>

namespace gs::crs {

enum class ProjectionType : uint8_t {
    Geographic = 0,
    AlbersEqualAreaConic,
    AzimuthalEquidistant,
    Bonne,
    Cassini,
    EckertIV,
    EckertVI,
    EquidistantConic,
    EquidistantCylindrical,
    Gnomonic,
    HotineObliqueMercator1Pt,
    HotineObliqueMercator2Pt,
    LambertAzimuthalEqualArea,
    LambertConformalConic,
    Mercator,
    MillerCylindrical,
    Mollweide,
    NewZealandMapGrid,
    ObliqueMercator,
    Orthographic,
    Polyconic,
    Robinson,
    RobinsonSterling,
    Sinusoidal,
    StatePlane,
    Stereographic,
    TransverseMercator,
    UTM,
    VanDerGrinten
};

inline constexpr std::size_t kProjectionTypeCount = 29;  // 28 projected + Geographic

[[nodiscard]] std::string_view projection_name(ProjectionType type) noexcept;
[[nodiscard]] std::optional<ProjectionType> parse_projection_name(std::string_view name) noexcept;

struct ProjectionParams {
    double central_longitude{0.0};       // lon_0 (degrees)
    double central_latitude{0.0};        // lat_0 (degrees)
    double standard_parallel_1{30.0};    // lat_1 (degrees; also lat_ts for Mercator/EqC/Stere when set)
    double standard_parallel_2{60.0};    // lat_2 (degrees)
    bool use_two_standard_parallels{true};
    double scale_factor{1.0};            // k_0
    double false_easting{0.0};           // x_0 (in CRS linear units)
    double false_northing{0.0};          // y_0 (in CRS linear units)

    // Hotine Oblique Mercator 1-Point (Azimuth) & Oblique Mercator
    double azimuth_deg{0.0};             // alpha (degrees east of north)
    std::optional<double> rectified_grid_angle_deg{};  // gamma (optional)

    // Hotine Oblique Mercator 2-Point
    double lat_1_pt{0.0}, lon_1_pt{0.0};
    double lat_2_pt{1.0}, lon_2_pt{1.0};

    // UTM
    int utm_zone{1};                     // 1..60
    bool utm_south{false};

    // State Plane (EPSG code, e.g. 26943 = NAD83 CA Zone 3 m, 2269 = NAD83 OR North ft)
    int state_plane_epsg{26943};

    // Output linear units (projected systems)
    LinearUnit unit{LinearUnit::Meters};
    double custom_unit_to_meters{1.0};
};

struct CustomCrsDef {
    std::string name{"Custom CRS"};
    ProjectionType projection{ProjectionType::Geographic};
    ProjectionParams params{};
    CustomDatum datum{CustomDatum::wgs84()};
};

// Build a PROJ definition string (or EPSG authority string for State Plane).
[[nodiscard]] core::Result<std::string> build_proj_string(const CustomCrsDef& def);

// Compiled projection / coordinate transform backed by PROJ 9.9 (and native
// Stirling-interpolation Robinson-Sterling). Thread-safe for concurrent calls
// when each thread uses its own engine instance (or via internal mutex).
class ProjectionEngine {
public:
    ProjectionEngine(const ProjectionEngine&) = delete;
    ProjectionEngine& operator=(const ProjectionEngine&) = delete;
    ProjectionEngine(ProjectionEngine&&) noexcept;
    ProjectionEngine& operator=(ProjectionEngine&&) noexcept;
    ~ProjectionEngine();

    // Build a single CRS engine supporting forward (lon/lat -> X/Y) and
    // inverse (X/Y -> lon/lat) on the CRS's own datum.
    [[nodiscard]] static core::Result<ProjectionEngine> create(const CustomCrsDef& def);

    // Build a full CRS-to-CRS transform (including datum shifts: Molodensky,
    // Bursa-Wolfe 7-param, or NTv2 .GSB grid shift).
    [[nodiscard]] static core::Result<ProjectionEngine> create_transform(
        const CustomCrsDef& src, const CustomCrsDef& dst);

    // Geographic (lon_deg, lat_deg on CRS datum) -> Projected (X, Y) in CRS units.
    [[nodiscard]] core::Result<core::Point2D> forward(double lon_deg, double lat_deg) const;

    // Projected (X, Y) in CRS units -> Geographic (lon_deg, lat_deg on CRS datum).
    [[nodiscard]] core::Result<core::Point2D> inverse(double x, double y) const;

    // Arbitrary src CRS -> dst CRS transform (lon/lat deg for Geographic, XY units for Projected).
    [[nodiscard]] core::Result<core::Point2D> transform(double x, double y) const;

    // Canonical WKT2:2019 string via PROJ (for create() engines).
    [[nodiscard]] core::Result<std::string> to_wkt2() const;

    [[nodiscard]] const std::string& proj_string() const noexcept;
    [[nodiscard]] ProjectionType projection_type() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit ProjectionEngine(std::unique_ptr<Impl> impl) noexcept;
};

}  // namespace gs::crs
