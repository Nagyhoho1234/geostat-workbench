#pragma once
// =============================================================================
//  gw/app/vector_import.hpp — point layers of vector files as datasets
//  (E-G-10, E-D-3: GDAL vector import)
// =============================================================================
//  Reads Shapefile, GeoPackage, GeoJSON, GML, GPX, MapInfo, KML, DXF, … through
//  Gridding Studio's gs_io vector codecs (GDAL/OGR for the GDAL formats) and
//  builds a Dataset like the CSV import:
//    * the point geometry gives the X / Y columns, and Z when the layer has 3D
//      points (unless use_z is false); a multi-point gives one row per point,
//      each with the feature's attributes;
//    * numeric attribute fields (integer or real) become Variable columns; a
//      field unset on a feature reads as NaN; text fields are left out and
//      listed;
//    * one layer per import: with several point layers the layer must be named;
//    * layers with lines or polygons are refused ("gw.vector.not_points"):
//      no centroids are made, because a centroid is not a sample location.
//  The Dataset has no CRS field: the CRS (name, EPSG, WKT) is returned for the
//  caller to report. Shared by the GUI (Data > Import vector points…) and
//  `gwb data import-vector`.
// =============================================================================

#include "gw/model/dataset.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace gw::app {

// True when gs_io (with GDAL for the OGR formats) is built in.
[[nodiscard]] bool vector_import_available() noexcept;

// Points GDAL's own PROJ context at the proj.db that gs_crs resolves (PROJ_DATA /
// PROJ_LIB, <exe>/../share/proj, the build-time directory), so a file's CRS can
// be read without PROJ_DATA set (gs_crs configures only its own contexts).
// Called by the vector and grid importers; idempotent; no-op without GDAL.
void configure_gdal_proj();

struct VectorLayerInfo {
    std::string name;
    std::size_t points = 0;        // point rows (multi-points counted per point)
    std::size_t other = 0;         // line / polygon parts
    bool has_z = false;
    std::vector<std::string> numeric_fields, text_fields;
};

struct VectorCrs {
    std::string name;              // "" = no CRS
    std::optional<int> epsg;
    std::string wkt;
};

struct VectorFileInfo {
    std::string format;            // "GeoJSON", "ESRI Shapefile", …
    std::vector<VectorLayerInfo> layers;   // layers with at least one feature, file order
    VectorCrs crs;
};

[[nodiscard]] Result<VectorFileInfo> inspect_vector(const std::filesystem::path&);

struct VectorImportOptions {
    std::string layer;                    // "" = the only layer with points
    bool use_z = true;                    // Z column from 3D points
    std::vector<std::string> variables;   // numeric fields to keep; empty = all
    std::string name;                     // dataset name; "" = file stem (+ ":layer" with several layers)
};

struct VectorImport {
    Dataset dataset;
    std::string layer;                    // as used
    VectorCrs crs;
    std::vector<std::string> text_fields; // left out
    std::size_t missing_cells = 0;        // unset numeric fields (NaN)
};

// Errors (InvalidArgument): "gw.vector.no_points", "gw.vector.layer_required"
// (message lists the point layers), "gw.vector.no_layer", "gw.vector.not_points",
// "gw.vector.no_field"; the reader's error otherwise.
[[nodiscard]] Result<VectorImport> import_vector_points(const std::filesystem::path&, const VectorImportOptions& = {});

}  // namespace gw::app
