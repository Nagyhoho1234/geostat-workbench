#pragma once
// =============================================================================
//  gs_crs/proj_env.hpp — PROJ runtime environment: proj.db / data directory
//  discovery (shared by every PROJ context created inside gs_crs) and
//  authority axis-order queries (northing-first vs easting-first) used by the
//  OGC clients for WMS 1.3 / WFS 1.1+ / WMTS coordinate swapping.
// =============================================================================

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// Forward declaration of PROJ's context type so this header does not require
// <proj.h> (PJ_CONTEXT is `typedef struct pj_ctx PJ_CONTEXT;`).
struct pj_ctx;

namespace gs::crs {

/// Resolve the directory holding PROJ's `proj.db`. Search order:
///   1. every entry of $PROJ_DATA, then $PROJ_LIB (path-list separated);
///   2. `<exe_dir>/../share/proj` (installed / staged layout: bin/ + share/proj/);
///   3. `<exe_dir>/share/proj` and `<exe_dir>/proj`;
///   4. the build-time PROJ data directory injected by CMake
///      (GS_PROJ_BUILD_DATA_DIR) — developer builds only.
/// The result is computed once per process and cached. Returns std::nullopt
/// when none of the candidates contains a `proj.db`.
[[nodiscard]] std::optional<std::filesystem::path> resolve_proj_data_dir();

/// Human-readable diagnostic for "PROJ cannot open proj.db": lists the
/// locations searched, or names the resolved file when it exists but could not
/// be opened. Intended for error messages after proj_database_available() fails.
[[nodiscard]] std::string proj_data_missing_message();

/// Apply the resolved data directory to a PROJ context (all gs_crs contexts go
/// through this). Returns true when a proj.db directory was resolved; when it
/// returns false PROJ may still find its compiled-in default database.
/// Cheap: does not open proj.db.
bool configure_proj_context(pj_ctx* ctx) noexcept;

/// True when `ctx` can open a PROJ database (opens it if not yet open).
[[nodiscard]] bool proj_database_available(pj_ctx* ctx) noexcept;

/// Result of an authority axis-order lookup.
enum class AxisOrder : unsigned char {
    EastingFirst,   ///< x = easting / longitude first (e.g. EPSG:3857, CRS:84, EPSG:4647)
    NorthingFirst,  ///< first axis points north/south (e.g. EPSG:4326, EPSG:3006, EPSG:7844)
    Unknown,        ///< PROJ could not resolve the CRS
};

/// Query PROJ for the authority-defined axis order of `crs` (accepts
/// "EPSG:4326", "4326", "urn:ogc:def:crs:EPSG::4326",
/// "http://www.opengis.net/def/crs/EPSG/0/4326", "CRS:84", WKT, PROJ strings).
/// Results are cached process-wide (thread-safe). Never throws.
[[nodiscard]] AxisOrder crs_axis_order(std::string_view crs) noexcept;

/// True when the CRS's first axis is a northing/latitude axis. Uses PROJ
/// (`crs_axis_order`); only if PROJ cannot resolve the CRS does it fall back to
/// the legacy heuristic "EPSG code in [4000, 4999] ⇒ lat/lon". CRS:84 /
/// OGC:CRS84 are always easting-first. Never throws.
[[nodiscard]] bool crs_is_northing_first(std::string_view crs_or_epsg) noexcept;

/// Whether the CRS is geographic, i.e. its horizontal coordinates are angles
/// on the ellipsoid (latitude / longitude) rather than linear units. Asks PROJ
/// for the coordinate-system type (BoundCRS / CompoundCRS are unwrapped); the
/// answer is cached process-wide together with the axis order (thread-safe).
/// Accepts the same spellings as crs_axis_order(). CRS:84 / OGC:CRS84 are
/// geographic. Returns std::nullopt when PROJ cannot resolve the CRS (unknown
/// code, no proj.db). Never throws.
[[nodiscard]] std::optional<bool> crs_geographic_from_proj(std::string_view crs) noexcept;

/// True when the CRS is geographic (degrees). Uses PROJ
/// (`crs_geographic_from_proj`); only if PROJ cannot resolve the CRS does it
/// fall back to the legacy heuristic "EPSG code in [4000, 4999]" — which is
/// wrong for e.g. EPSG:4978 (geocentric, metres) and EPSG:7844 / EPSG:6318
/// (geographic, outside the block). Never throws.
[[nodiscard]] bool crs_is_geographic(std::string_view crs_or_epsg) noexcept;

/// Extract an EPSG code from the usual OGC spellings ("EPSG:4326",
/// "urn:ogc:def:crs:EPSG:6.6:4326", ".../def/crs/EPSG/0/4326", bare "4326").
[[nodiscard]] std::optional<int> parse_epsg_code(std::string_view crs) noexcept;

}  // namespace gs::crs
