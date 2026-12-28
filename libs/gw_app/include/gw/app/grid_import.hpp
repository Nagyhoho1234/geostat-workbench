#pragma once
// =============================================================================
//  gw/app/grid_import.hpp — grid import (review D-10), the inverse of
//  grid_export.hpp
// =============================================================================
//  Surfer .grd (Surfer 6 ASCII/binary, Surfer 7), GeoTIFF, ESRI ASCII and VTK
//  through Gridding Studio's gs_io (one band; the Surfer blank value and the
//  file's no-data value become NaN); GeoEAS through gw::geoeas::read_grid,
//  which needs the grid definition (a GeoEAS file stores no geometry) and
//  keeps every column as a band. The GridDef comes from GridDef::from_gs2d
//  (cell centres = GS nodes); a one-row or one-column grid takes the cell size
//  of the other axis. Shared by the GUI (Data > Import grid…) and
//  `gwb data import-grid`.
// =============================================================================

#include "gw/app/grid_export.hpp"
#include "gw/model/grid.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace gw::app {

[[nodiscard]] bool import_format_available(GridExportFormat) noexcept;   // as export_format_available

struct GridImportOptions {
    GridExportFormat format = GridExportFormat::Auto;   // Auto: from the extension (export_format_for)
    std::string band = "value";                         // name of the band (not GeoEAS: column names)
    std::optional<GridDef> geoeas_def;                  // required for GeoEAS
};

struct GridImport {
    Grid grid;                  // band_notes: "imported from <file> (<format>)"
    GridExportFormat format = GridExportFormat::Auto;   // as used
    std::string crs_wkt;        // the file's CRS (WKT), "" = none; the Grid has no CRS field
    std::size_t blank_cells = 0;
};

// Errors: "gw.app.unknown_format" (extension), "gw.app.missing_input" (GeoEAS
// without a GridDef), the reader's error otherwise.
[[nodiscard]] Result<GridImport> import_grid(const std::filesystem::path&, const GridImportOptions& = {});

}  // namespace gw::app
