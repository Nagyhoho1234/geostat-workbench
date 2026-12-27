#pragma once
// =============================================================================
//  gs_crs/reproject_vector.hpp — Batch parallel vector reprojection with
//  adaptive curve densification, DMS <-> DD conversion and cosine lat/lon
//  distortion helpers (Task T-019, Spec Ch. 3 & 27).
//
//  Contents
//  --------
//  1. DMS <-> DD
//       * dd_to_dms()          decimal degrees -> signed {deg, min, sec}
//       * format_dms()         decimal degrees -> "105 13 30 W" / "105°13'30\"W"
//                              / "105 13.5 W" / "105.23 W" (DMS / DM / DD styles)
//       * parse_dms()          lenient parser: "105 13 30 W", "105°13'30\"W",
//                              "105d13m30sW", "105:13:30", "-105 13 30",
//                              "W 105 13 30", "105 13.5", "105.225", ...
//       * parse_lonlat_dms()   pair parser  ("40 00 30 N, 105 13 30 W")
//       * format_lonlat_dms()  pair formatter ("lat, lon")
//     Angles are validated against their axis: |lon| <= 180, |lat| <= 90,
//     minutes and seconds in [0, 60). Rounding in dd_to_dms()/format_dms()
//     carries cleanly (59.9999 s -> next minute, 179°59'59.9999" -> 180°).
//
//  2. VectorReprojector — a thread-safe, copyable CRS-to-CRS vector transform
//     built from T-017 CRS definitions (CustomCrsDef), raw PROJ / WKT strings
//     or EPSG codes. Coordinates follow the T-017 convention: x = longitude
//     (degrees) for geographic CRSs and x = easting for projected CRSs,
//     y = latitude / northing. Internally every worker thread owns a private
//     PROJ context/pipeline (the cached pipeline objects are never shared), so
//     concurrent transform() calls on one VectorReprojector are data-race free.
//
//  3. Batch API
//       * reproject_points()          parallel point-batch transform (chunked
//                                     work stealing over std::thread workers,
//                                     optional JobContext cancellation/progress)
//       * reproject_points_inplace()  same, in place
//       * reproject_polyline() / reproject_polylines()
//                                     transform polylines with ADAPTIVE CURVE
//                                     DENSIFICATION: each source segment is
//                                     recursively bisected (midpoint in source
//                                     space, projected and compared against the
//                                     target-space chord) until the deviation
//                                     of the projected curve from straight
//                                     chords is <= DensifyOptions::tolerance.
//     Invalid points (non-finite input, outside a projection's domain, ...)
//     are counted; by default the batch call then fails with
//     ErrorCode::InvalidArgument, or writes NaN and succeeds when
//     BatchReprojectOptions::allow_invalid is set.
//
//  4. Cosine lat/lon distortion helpers
//       * cosine_distortion_factor(lat)       = cos(lat)           (0 at poles)
//       * cosine_compression_factor(lat)      = 1 / cos(lat)
//       * meters_per_degree_longitude(lat)    WGS84/ellipsoid exact
//       * meters_per_degree_latitude(lat)     WGS84/ellipsoid exact
//       * cosine_corrected_lon_span()         dlon * cos(lat)
//       * lon_span_for_ground_distance()      ground metres -> degrees lon
//       * local_distortion()                  Jacobian-derived local scale
//                                             factors of any ProjectionEngine:
//                                             east/north scale, area scale,
//                                             angular distortion and meridian
//                                             convergence at (lon, lat).
//
//  Performance: 8 worker threads reproject 1,000,000 UTM points to geographic
//  coordinates in well under 100 ms (see tests/unit/test_t-019.cpp).
// =============================================================================

#include "custom_crs.hpp"
#include "projections.hpp"

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::crs {

namespace detail {
struct TransformSpec;
struct VectorReprojectorAccess;
}  // namespace detail

// =============================================================================
//  1. DMS <-> DD
// =============================================================================

enum class DmsAxis : std::uint8_t { Longitude, Latitude };

enum class DmsStyle : std::uint8_t {
    DegreesMinutesSeconds,  // 105 13 30 W   / 105°13'30"W
    DegreesMinutes,         // 105 13.5 W    / 105°13.5'W
    DecimalDegrees          // 105.225 W     / 105.225°W
};

// Signed angle split into degrees / minutes / seconds of magnitude.
struct DmsAngle {
    int degrees{0};        // magnitude, 0..180
    int minutes{0};        // magnitude, 0..59
    double seconds{0.0};   // magnitude, [0, 60)
    bool negative{false};

    [[nodiscard]] double to_dd() const noexcept {
        const double mag = double(degrees) + double(minutes) / 60.0 + seconds / 3600.0;
        return negative ? -mag : mag;
    }
};

struct DmsFormatOptions {
    DmsStyle style{DmsStyle::DegreesMinutesSeconds};
    int decimals{0};                 // DD: 0..15 digits; DM / DMS: 0..9 digits
    bool hemisphere{true};           // E/W or N/S suffix (false => leading '-')
    bool lowercase_hemisphere{false};
    bool use_symbols{false};         // ° ' " instead of spaces
    bool pad_degrees{false};         // zero-pad degrees to 3 (lon) / 2 (lat)
    bool suppress_trailing_zeros{false};
    bool absolute_value{false};      // drop the leading '-' when hemisphere == false
};

// Decimal degrees -> DMS parts. `decimals` (clamped to 0..9) is the number of
// fractional digits kept on the seconds component; rounding carries into
// minutes / degrees. Returns InvalidArgument for non-finite input or |dd| > 180.
[[nodiscard]] core::Result<DmsAngle> dd_to_dms(double dd, int decimals = 0);

// Formats decimal degrees according to `opts`. Longitude picks E/W, latitude
// picks N/S. Returns InvalidArgument for non-finite input or out-of-range
// values (|lon| > 180, |lat| > 90).
[[nodiscard]] core::Result<std::string> format_dms(double dd, DmsAxis axis,
                                                   const DmsFormatOptions& opts = {});

// Lenient DMS parser. Accepts degrees/minutes/seconds separated by spaces,
// ':', '°', '\'', '"', or d/m/s unit letters; a leading or trailing hemisphere
// letter (N/S for latitude, E/W for longitude); a leading '-' sign; and 1, 2
// or 3 numeric components ("105.225", "105 13.5", "105 13 30"). The result is
// validated against `axis` (range and hemisphere letter).
[[nodiscard]] core::Result<double> parse_dms(std::string_view text, DmsAxis axis);

// Pair parsing: "40 00 30 N, 105 13 30 W" (with comma, hemisphere letters assign
// the axes automatically; without hemisphere letters `lat_first` decides the
// order). Without a comma both values must end in an UPPERCASE hemisphere
// letter ("40 00 30 N 105 13 30 W"). Returns Point2D{lon_deg, lat_deg}.
[[nodiscard]] core::Result<core::Point2D> parse_lonlat_dms(std::string_view text,
                                                           bool lat_first = true);

// Pair formatting: "<latitude>, <longitude>" with the supplied options.
[[nodiscard]] core::Result<std::string> format_lonlat_dms(double lon_deg, double lat_deg,
                                                          const DmsFormatOptions& opts = {});

// =============================================================================
//  2. VectorReprojector
// =============================================================================

// Adaptive densification settings for polyline / polygon-ring reprojection.
struct DensifyOptions {
    // Maximum allowed deviation (in TARGET CRS units: metres for projected
    // targets, degrees for geographic targets) between the projected curve and
    // the emitted straight chords. <= 0 disables densification (vertices are
    // transformed 1:1).
    double tolerance{0.0};
    // Maximum recursive bisections per source segment (valid range 0..24).
    int max_depth{16};
    // Also densify the closing segment last -> first (polygon rings, NaN-free).
    bool closed{false};
    // Safety cap on the number of emitted vertices of one polyline.
    std::size_t max_points{2'000'000};
};

// A compiled, thread-safe CRS-to-CRS vector transform. Cheap to copy (copies
// share the immutable transform definition); each OS thread lazily creates and
// caches its own PROJ pipeline.
class VectorReprojector {
public:
    VectorReprojector(const VectorReprojector&) = default;
    VectorReprojector(VectorReprojector&&) noexcept = default;
    VectorReprojector& operator=(const VectorReprojector&) = default;
    VectorReprojector& operator=(VectorReprojector&&) noexcept = default;
    ~VectorReprojector() = default;

    // From T-017 CRS definitions (CustomCrsDef with projection, params, datum).
    [[nodiscard]] static core::Result<VectorReprojector> from_defs(const CustomCrsDef& src,
                                                                  const CustomCrsDef& dst);
    // From raw PROJ strings ("+proj=utm +zone=13 ...", "+proj=longlat ...") or
    // authority strings ("EPSG:32613"). Same syntax PROJ's proj_create accepts.
    [[nodiscard]] static core::Result<VectorReprojector> from_proj_strings(
        std::string_view src_proj, std::string_view dst_proj);
    // From WKT1/WKT2 strings.
    [[nodiscard]] static core::Result<VectorReprojector> from_wkt(std::string_view src_wkt,
                                                                  std::string_view dst_wkt);
    // From EPSG codes (e.g. 32613 -> 4326). Both must be positive.
    [[nodiscard]] static core::Result<VectorReprojector> from_epsg(int src_epsg, int dst_epsg);

    // Single point: src (x, y) -> dst (x, y). Non-finite input or a point
    // outside the transform's domain yields ErrorCode::InvalidArgument.
    [[nodiscard]] core::Result<core::Point2D> transform(double x, double y) const;
    [[nodiscard]] core::Result<core::Point2D> transform(const core::Point2D& p) const {
        return transform(p.x, p.y);
    }

    // The inverse direction (swaps source and target).
    [[nodiscard]] VectorReprojector reversed() const;

    [[nodiscard]] bool is_identity() const noexcept;
    [[nodiscard]] bool source_is_geographic() const noexcept;
    [[nodiscard]] bool target_is_geographic() const noexcept;
    [[nodiscard]] const std::string& source_definition() const noexcept;
    [[nodiscard]] const std::string& target_definition() const noexcept;

private:
    explicit VectorReprojector(std::shared_ptr<const detail::TransformSpec> spec) noexcept;
    std::shared_ptr<const detail::TransformSpec> spec_;
    friend struct detail::VectorReprojectorAccess;
};

// =============================================================================
//  3. Batch API
// =============================================================================

struct BatchReprojectOptions {
    // 0 => use the JobContext thread budget, else hardware concurrency.
    std::uint32_t max_threads{0};
    // false (default): any failing point fails the whole call with
    //                  ErrorCode::InvalidArgument.
    // true: failing points are written as (NaN, NaN) and counted in the report.
    bool allow_invalid{false};
};

inline constexpr std::size_t kNoInvalidIndex = static_cast<std::size_t>(-1);

struct BatchReprojectReport {
    std::size_t count{0};                           // points processed
    std::size_t invalid_count{0};                   // points that failed
    std::size_t first_invalid_index{kNoInvalidIndex};  // kNoInvalidIndex if none
};

// Parallel batch transform. dst.size() must equal src.size() (otherwise
// InvalidArgument). Fails with Cancelled if JobContext cancellation is
// requested before completion. Progress (0..1) is reported when the
// JobContext has a callback.
[[nodiscard]] core::Result<BatchReprojectReport> reproject_points(
    const VectorReprojector& xf, std::span<const core::Point2D> src,
    std::span<core::Point2D> dst, const BatchReprojectOptions& opts = {},
    core::JobContext* job = nullptr);

// In-place variant of reproject_points().
[[nodiscard]] core::Result<BatchReprojectReport> reproject_points_inplace(
    const VectorReprojector& xf, std::span<core::Point2D> points,
    const BatchReprojectOptions& opts = {}, core::JobContext* job = nullptr);

// Transforms one polyline (or polygon ring) vertex by vertex, inserting
// densification vertices wherever the projected curve deviates more than
// opts.tolerance from a straight chord. Endpoints are always preserved
// exactly; with opts.closed the ring is closed (last emitted vertex == first
// transformed vertex). Fails with InvalidArgument on a non-finite source
// vertex or a vertex that cannot be reprojected.
[[nodiscard]] core::Result<std::vector<core::Point2D>> reproject_polyline(
    const VectorReprojector& xf, std::span<const core::Point2D> vertices,
    const DensifyOptions& opts = {}, core::JobContext* job = nullptr);

// Parallel across polylines (one polyline per work item), result order is
// identical to the input order. On any failed polyline the first error (in
// input order) is returned.
[[nodiscard]] core::Result<std::vector<std::vector<core::Point2D>>> reproject_polylines(
    const VectorReprojector& xf, std::span<const std::vector<core::Point2D>> polylines,
    const DensifyOptions& opts = {}, std::uint32_t max_threads = 0,
    core::JobContext* job = nullptr);

// =============================================================================
//  4. Cosine lat/lon distortion helpers
// =============================================================================

// cos(latitude) — the factor that compresses an east-west degree of longitude
// relative to a degree of latitude. Returns 0 at |lat| == 90, and
// InvalidArgument for non-finite input or |lat| > 90.
[[nodiscard]] core::Result<double> cosine_distortion_factor(double latitude_deg);

// 1 / cos(latitude) — how much longitude is stretched when a degree of
// longitude is drawn with the same screen length as a degree of latitude.
// InvalidArgument for |lat| > 90, non-finite input, or the poles.
[[nodiscard]] core::Result<double> cosine_compression_factor(double latitude_deg);

// True east-west ground length of one degree of longitude at `latitude_deg`
// on the given ellipsoid (N(lat) * cos(lat) * pi / 180). Zero at the poles.
[[nodiscard]] core::Result<double> meters_per_degree_longitude(
    double latitude_deg, const Ellipsoid& ellipsoid = Ellipsoid::wgs84());

// True north-south ground length of one degree of latitude at `latitude_deg`
// on the given ellipsoid (M(lat) * pi / 180).
[[nodiscard]] core::Result<double> meters_per_degree_latitude(
    double latitude_deg, const Ellipsoid& ellipsoid = Ellipsoid::wgs84());

// Cosine-corrected longitude span: lon_span_deg * cos(latitude_deg).
[[nodiscard]] core::Result<double> cosine_corrected_lon_span(double lon_span_deg,
                                                             double latitude_deg);

// Longitude span (degrees) that spans `ground_distance_m` metres of true
// east-west ground distance at `latitude_deg` on the given ellipsoid.
[[nodiscard]] core::Result<double> lon_span_for_ground_distance(
    double ground_distance_m, double latitude_deg,
    const Ellipsoid& ellipsoid = Ellipsoid::wgs84());

// Local metric distortion of a projection at one geographic point, derived
// from the Jacobian of ProjectionEngine::forward by central differences.
struct LocalDistortion {
    double lon_deg{0.0};
    double lat_deg{0.0};
    // Projected length per true ground metre along the parallel / meridian
    // (1.0 = true scale; uses crs_unit_to_meters to convert CRS units to m).
    double east_scale{1.0};
    double north_scale{1.0};
    // Area distortion = |det J| scaled by the true local ground area.
    // Conformal projections: area_scale == east_scale * north_scale;
    // equal-area projections: area_scale == 1.
    double area_scale{1.0};
    // |90 deg - angle between projected parallel and meridian|; 0 for
    // conformal projections.
    double angular_distortion_deg{0.0};
    // Meridian convergence: azimuth (deg, clockwise positive) of grid north
    // measured from true north: 0 at a projection's central meridian.
    double meridian_convergence_deg{0.0};
    // Reference cos(latitude) at this point.
    double cosine{1.0};
};

// Jacobian-based local distortion of `engine` (forward projection, lon/lat in
// degrees) at (lon_deg, lat_deg). `ellipsoid` is the datum of the projection
// (used for true ground distances), `crs_unit_to_meters` the projection's
// linear unit (1.0 for metres).
[[nodiscard]] core::Result<LocalDistortion> local_distortion(
    const ProjectionEngine& engine, double lon_deg, double lat_deg,
    const Ellipsoid& ellipsoid = Ellipsoid::wgs84(), double crs_unit_to_meters = 1.0);

}  // namespace gs::crs
