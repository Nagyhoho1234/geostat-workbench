#pragma once
// =============================================================================
//  gs_io/vector_codecs.hpp — GDAL/OGR & Native Vector/CAD Codecs
//  (Task T-028, Spec Ch. 8, 26, 32)
//
//  Supported formats:
//    * ESRI Shapefile (.shp + .dbf + .shx + .prj) — 2D & 3D (Z) + DBF attrs
//    * AutoCAD DXF (.dxf) — 64-bit double LWPOLYLINE (group 38 Z) & 3D POLYLINE
//    * GeoJSON (.geojson), GML (.gml), KML (.kml), KMZ (.kmz via libzip),
//      GPX (.gpx), MapInfo MIF/TAB (.mif/.tab), Atlas BNA (.bna),
//      Golden Software Boundary (.gsb), MicroStation DGN (.dgn),
//      Arc/Info E00 (.e00), IHO S-57 (.000), SEG-P1 (.sp1/.p1),
//      Stanford PLY (.ply), Legacy VTK POLYDATA (.vtk).
//    * Dedicated Ch. 8 `Export Contours` helpers for 64-bit DXF & 3D SHP.
// =============================================================================

#include "../../gs_crs/src/sidecars.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace gs::io {

enum class VectorFormat : uint8_t {
    Auto = 0,
    Shapefile,
    Dxf,
    GeoJson,
    Gml,
    Kml,
    Kmz,
    Gpx,
    MapInfoMif,
    MapInfoTab,
    Bna,
    Gsb,
    Dgn,
    E00,
    S57,
    SegP1,
    Ply,
    Vtk,
    GeoPackage,
};

enum class VectorGeomKind : uint8_t {
    Point = 0,
    Polyline = 1,
    Polygon = 2,
};

struct VectorVertex {
    double x{0.0};
    double y{0.0};
    double z{0.0};
};

using VectorAttrValue = std::variant<std::string, int64_t, double>;

struct VectorAttr {
    std::string name;
    VectorAttrValue value;
};

struct VectorFeature {
    std::string id;
    std::string layer{"0"};
    VectorGeomKind kind{VectorGeomKind::Point};
    bool has_z{false};
    std::vector<VectorVertex> vertices;               ///< Point(1), Polyline(>=2), Polygon outer ring(>=3)
    std::vector<std::vector<VectorVertex>> holes;     ///< Optional interior rings for Polygon
    std::vector<VectorAttr> attributes;

    [[nodiscard]] std::optional<double> attr_double(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::string> attr_string(std::string_view name) const;
    void set_attr(std::string name, VectorAttrValue val);
};

struct VectorDataset {
    std::string name{"layer"};
    VectorFormat format{VectorFormat::Auto};
    std::optional<crs::SpatialReferenceSidecar> crs{};
    std::vector<VectorFeature> features;
};

struct VectorWriteOptions {
    VectorFormat format{VectorFormat::Auto};
    bool dxf_use_lwpolyline{true};  ///< True -> LWPOLYLINE (with group 38 Z); false -> 3D POLYLINE/VERTEX
    bool force_3d{false};           ///< Emit 3D geometry even if features are 2D
    bool write_prj_sidecar{true};   ///< Write .prj alongside .shp/.dxf when CRS is set
    bool write_gsr2_sidecar{false}; ///< Write .gsr2 JSON sidecar when CRS is set
    bool ply_binary{false};         ///< True -> write binary_little_endian 1.0 PLY
};

struct ContourLine {
    double z_level{0.0};
    bool is_major{false};
    bool closed{false};
    std::vector<core::Point2D> points;
};

// --- Format detection & registry --------------------------------------------

[[nodiscard]] VectorFormat detect_vector_format(const std::filesystem::path& path) noexcept;
[[nodiscard]] std::string_view vector_format_name(VectorFormat fmt) noexcept;
[[nodiscard]] std::vector<VectorFormat> supported_vector_formats();

// --- Universal read / write -------------------------------------------------

[[nodiscard]] core::Result<VectorDataset> read_vector_file(
    const std::filesystem::path& path,
    VectorFormat format_hint = VectorFormat::Auto);

[[nodiscard]] core::Result<void> write_vector_file(
    const std::filesystem::path& path,
    const VectorDataset& dataset,
    const VectorWriteOptions& opts = {});

// --- Ch. 8 Dedicated `Export Contours` APIs ---------------------------------

/// Export contour lines to 64-bit double-precision DXF (`LWPOLYLINE` or `3D POLYLINE`)
/// with Z elevation preserved on every contour and optional `.prj` sidecar.
[[nodiscard]] core::Result<void> export_contours_dxf_64bit(
    const std::filesystem::path& path,
    std::span<const ContourLine> contours,
    bool use_3d_polyline = false,
    const std::optional<crs::SpatialReferenceSidecar>& crs = std::nullopt);

/// Export contour lines to 3D ESRI Shapefile (`wkbLineString25D`) with numeric
/// `ZLEVEL` and `MAJOR` fields in `.DBF` plus `.PRJ` sidecar.
[[nodiscard]] core::Result<void> export_contours_shp_3d(
    const std::filesystem::path& path,
    std::span<const ContourLine> contours,
    const std::optional<crs::SpatialReferenceSidecar>& crs = std::nullopt);

}  // namespace gs::io
