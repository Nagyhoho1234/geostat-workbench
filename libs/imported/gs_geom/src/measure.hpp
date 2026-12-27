#pragma once
// =============================================================================
//  gs_geom/measure.hpp — Planar Measure & Geometry Attributes Engine
//  (Task T-064, Spec Ch. 25 & Ch. 26: 14 linear / 16 area units, spherical
//   CRS guard for length/perimeter/area, non-overwriting attribute injection)
// =============================================================================

#include "primitives.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>

namespace gs::geom {

/// All 14 Ch. 25 linear units (exact mtDistUnit enum indices 0..13).
enum class LinearUnit : std::uint8_t {
    Millimeters   = 0,
    Centimeters   = 1,
    Meters        = 2,
    Kilometers    = 3,
    Inches        = 4,
    Feet          = 5,
    SurveyFeet    = 6,
    Yards         = 7,
    Miles         = 8,
    NauticalMiles = 9,
    Chains        = 10,
    Rods          = 11,
    Links         = 12,
    Fathoms       = 13,
};

inline constexpr std::size_t kLinearUnitCount = 14;

/// All 16 Ch. 25 area units (exact mtAreaUnit enum indices 0..15).
enum class AreaUnit : std::uint8_t {
    SquareMillimeters   = 0,
    SquareCentimeters   = 1,
    SquareMeters        = 2,
    SquareKilometers    = 3,
    SquareInches        = 4,
    SquareFeet          = 5,
    SquareSurveyFeet    = 6,
    SquareYards         = 7,
    SquareMiles         = 8,
    SquareNauticalMiles = 9,
    SquareChains        = 10,
    SquareRods          = 11,
    SquareLinks         = 12,
    SquareFathoms       = 13,
    Hectares            = 14,
    Acres               = 15,
};

inline constexpr std::size_t kAreaUnitCount = 16;

/// Coordinate space for Measure & Add Geometry Attributes (Ch. 26).
enum class MeasureSpace : std::uint8_t {
    Page  = 0,  ///< Paper space (always planar, any attribute allowed).
    Local = 1,  ///< Layer source CRS.
    Map   = 2,  ///< Map target CRS.
};

struct MeasureCrsContext {
    MeasureSpace space{MeasureSpace::Map};
    bool is_spherical{false};         ///< True for Geographic / Lat-Lon CRS (blocks planar length/area unless geodesic=true).
    double source_unit_to_meter{1.0}; ///< Linear unit scale of input coordinates to meters (> 0).
    bool geodesic{false};             ///< When true with is_spherical (and space != Page), use ellipsoidal geodesic distance & area.
    double semi_major_a{6378137.0};   ///< Reference ellipsoid semi-major axis in meters (WGS84 default).
    double inverse_flattening{298.257223563}; ///< Reference ellipsoid 1/f (0.0 for sphere; WGS84 default).
};

// --- Unit metadata & conversion ---------------------------------------------

[[nodiscard]] double meters_per_linear_unit(LinearUnit unit) noexcept;
[[nodiscard]] double sq_meters_per_area_unit(AreaUnit unit) noexcept;

[[nodiscard]] std::string_view linear_unit_name(LinearUnit unit) noexcept;
[[nodiscard]] std::string_view area_unit_name(AreaUnit unit) noexcept;

[[nodiscard]] std::optional<LinearUnit> parse_linear_unit(std::string_view name) noexcept;
[[nodiscard]] std::optional<AreaUnit> parse_area_unit(std::string_view name) noexcept;

[[nodiscard]] gs::core::Result<double> convert_linear(double value, LinearUnit from, LinearUnit to) noexcept;
[[nodiscard]] gs::core::Result<double> convert_area(double value, AreaUnit from, AreaUnit to) noexcept;

// --- Planar measurements (Ch. 25 Measure tool) ------------------------------

struct PolylineMeasureResult {
    std::vector<double> segment_lengths;  ///< In requested `linear_unit`.
    double total_length{0.0};             ///< Sum of segment lengths in `linear_unit`.
    double last_segment_length{0.0};
    double last_segment_azimuth_deg{0.0}; ///< Clockwise from +Y (North), [0, 360).
    std::size_t vertex_count{0};
};

struct PolygonMeasureResult {
    std::vector<double> outer_segment_lengths;  ///< In requested `linear_unit`.
    double total_perimeter{0.0};                ///< Outer + hole perimeters in `linear_unit`.
    double enclosed_area{0.0};                  ///< Outer area - hole areas in `area_unit`.
    gs::core::Point2D centroid{};               ///< Area-weighted planar centroid in input coords.
    std::size_t ring_count{1};
    std::size_t vertex_count{0};
};

/// Returns true iff planar length/perimeter/area calculations are permitted.
[[nodiscard]] bool allows_planar_measurement(const MeasureCrsContext& crs) noexcept;

/// Ellipsoidal geodesic inverse result (distance + forward azimuths).
struct GeodesicInverseResult {
    double distance_m{0.0};
    double azimuth1_deg{0.0};  ///< Initial forward azimuth at point 1, clockwise from North [0, 360).
    double azimuth2_deg{0.0};  ///< Final forward azimuth at point 2, clockwise from North [0, 360).
};

/// Compute ellipsoidal geodesic distance and forward azimuths between two
/// geographic points (lon, lat in degrees) on the specified ellipsoid (WGS84 default).
[[nodiscard]] gs::core::Result<GeodesicInverseResult> geodesic_inverse(
    double lon1_deg, double lat1_deg, double lon2_deg, double lat2_deg,
    double semi_major_a = 6378137.0, double inverse_flattening = 298.257223563);

/// Measure polyline length and last-segment azimuth on an ellipsoid (vertices are lon=x, lat=y deg).
[[nodiscard]] gs::core::Result<PolylineMeasureResult> measure_geodesic_polyline(
    const PolylineFeature& polyline,
    LinearUnit linear_unit = LinearUnit::Meters,
    double semi_major_a = 6378137.0,
    double inverse_flattening = 298.257223563);

/// Measure polygon perimeter and ellipsoidal geodesic enclosed area (vertices are lon=x, lat=y deg).
[[nodiscard]] gs::core::Result<PolygonMeasureResult> measure_geodesic_polygon(
    const PolygonFeature& outer_ring,
    std::span<const PolygonFeature> holes = {},
    LinearUnit linear_unit = LinearUnit::Meters,
    AreaUnit area_unit = AreaUnit::SquareMeters,
    double semi_major_a = 6378137.0,
    double inverse_flattening = 298.257223563);

[[nodiscard]] gs::core::Result<PolylineMeasureResult> measure_polyline(
    const PolylineFeature& polyline,
    const MeasureCrsContext& crs = {},
    LinearUnit linear_unit = LinearUnit::Meters);

[[nodiscard]] gs::core::Result<PolygonMeasureResult> measure_polygon(
    const PolygonFeature& outer_ring,
    std::span<const PolygonFeature> holes = {},
    const MeasureCrsContext& crs = {},
    LinearUnit linear_unit = LinearUnit::Meters,
    AreaUnit area_unit = AreaUnit::SquareMeters);

// --- Geometry Attributes engine (Ch. 26 "Add Geometry Attributes") ----------

struct GeometryAttributeFlags {
    bool area{false};
    bool length{false};
    bool perimeter{false};
    bool position_x{false};
    bool position_y{false};
    bool rings{false};
    bool vertices{false};

    [[nodiscard]] static GeometryAttributeFlags all() noexcept {
        return GeometryAttributeFlags{true, true, true, true, true, true, true};
    }
};

struct GeometryAttributeOptions {
    MeasureCrsContext crs{};
    LinearUnit length_unit{LinearUnit::Meters};
    AreaUnit area_unit{AreaUnit::SquareMeters};
    GeometryAttributeFlags flags{};
};

/// Add selected geometry attributes to a Point (Position X/Y, Vertices=1;
/// rejects Area/Length/Perimeter on spherical CRS if requested, else skips
/// inapplicable area/length/perimeter for points). Existing attribute names
/// are never overwritten — colliding names receive " 1", " 2", ...
[[nodiscard]] gs::core::Result<std::vector<std::string>> add_geometry_attributes(
    PointFeature& point, const GeometryAttributeOptions& opts);

/// Add selected geometry attributes to a Polyline (Length, Position X/Y midpoint
/// or centroid, Vertices; rejects Length on spherical CRS).
[[nodiscard]] gs::core::Result<std::vector<std::string>> add_geometry_attributes(
    PolylineFeature& polyline, const GeometryAttributeOptions& opts);

/// Add selected geometry attributes to a Polygon with optional holes (Area,
/// Perimeter, Position X/Y centroid, Rings, Vertices; rejects Area/Perimeter
/// on spherical CRS).
[[nodiscard]] gs::core::Result<std::vector<std::string>> add_geometry_attributes(
    PolygonFeature& polygon,
    const GeometryAttributeOptions& opts,
    std::span<const PolygonFeature> holes = {});

}  // namespace gs::geom
