#pragma once
// =============================================================================
//  gw/app/grid_export.hpp — grid export (wave 4)
// =============================================================================
//  GeoEAS (every band, 2D or 3D, GSLIB order) through gw::geoeas; Surfer 7
//  .grd, GeoTIFF, ESRI ASCII and VTK through Gridding Studio's gs_io (one
//  band of a 2D grid; NaN → the Surfer blank value). Shared by the GUI (Data
//  → Export grid…, tree "Export grid…") and `gwb export`.
// =============================================================================

#include "gw/model/grid.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace gw::app {

enum class GridExportFormat : std::uint8_t { Auto, GeoEas, SurferGrd, GeoTiff, EsriAscii, Vtk };

// Auto: from the extension (.dat .gslib .out .geoeas → GeoEAS, .grd → Surfer 7,
// .tif .tiff → GeoTIFF, .asc → ESRI ASCII, .vtk → VTK); fails with
// InvalidArgument "gw.app.unknown_format" otherwise.
[[nodiscard]] Result<GridExportFormat> export_format_for(const std::filesystem::path&);
[[nodiscard]] bool export_format_available(GridExportFormat) noexcept;   // gs_io built (GDAL for GeoTIFF)

// band: "" = the first band (ignored for GeoEAS, which writes every band).
// Non-GeoEAS formats refuse 3D grids ("gw.app.export_not_2d").
[[nodiscard]] Result<void> export_grid(const Grid&, const std::filesystem::path&, const std::string& band = {},
                                       GridExportFormat = GridExportFormat::Auto);

}  // namespace gw::app
