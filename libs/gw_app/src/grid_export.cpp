#include "gw/app/grid_export.hpp"

#include "gw/model/geoeas.hpp"

#if defined(GW_APP_HAVE_GS_IO)
#include "gdal_grids.hpp"
#include "surfer_grd.hpp"
#include "gs/core/grid2d.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>

namespace gw::app {

Result<GridExportFormat> export_format_for(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".dat" || ext == ".gslib" || ext == ".out" || ext == ".geoeas") return GridExportFormat::GeoEas;
    if (ext == ".grd") return GridExportFormat::SurferGrd;
    if (ext == ".tif" || ext == ".tiff") return GridExportFormat::GeoTiff;
    if (ext == ".asc") return GridExportFormat::EsriAscii;
    if (ext == ".vtk") return GridExportFormat::Vtk;
    return make_gw_error(ErrorCode::InvalidArgument, "gw.app.unknown_format",
                         "unknown grid format '" + ext + "' (use .dat, .grd, .tif, .asc or .vtk)");
}

bool export_format_available(GridExportFormat f) noexcept {
    if (f == GridExportFormat::GeoEas || f == GridExportFormat::Auto) return true;
#if defined(GW_APP_HAVE_GS_IO)
#if defined(GW_APP_HAVE_GDAL)
    return true;
#else
    // N-52: Esri ASCII is written through GDAL (AAIGrid) as well.
    return f != GridExportFormat::GeoTiff && f != GridExportFormat::EsriAscii;
#endif
#else
    return false;
#endif
}

Result<void> export_grid(const Grid& grid, const std::filesystem::path& path, const std::string& band,
                         GridExportFormat format) {
    if (auto v = grid.validate(); !v) return v.error();
    if (format == GridExportFormat::Auto) {
        auto f = export_format_for(path);
        if (!f) return f.error();
        format = *f;
    }
    if (format == GridExportFormat::GeoEas) return geoeas::write_grid(path, grid);
    if (!export_format_available(format))
        return make_gw_error(ErrorCode::InvalidArgument, kNotImplemented, "this grid format is not available in this build");
    if (!grid.def.is2d())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.app.export_not_2d",
                             "only GeoEAS stores 3D grids; choose a .dat file");
    const std::vector<double>* values = band.empty() ? (grid.bands.empty() ? nullptr : &grid.bands.front()) : grid.band(band);
    if (!values) return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input", "the grid has no band '" + band + "'");
#if defined(GW_APP_HAVE_GS_IO)
    auto geom = grid.def.to_gs2d();
    if (!geom) return geom.error();
    gs::core::Grid2D g;
    g.geom = *geom;
    g.z.resize(values->size());
    // Both orders are x fastest, then y from ymin upwards.
    for (std::size_t i = 0; i < values->size(); ++i)
        g.z[i] = std::isfinite((*values)[i]) ? (*values)[i] : gs::core::kNoDataValue;
    g.recompute_extents();
    JobContext job;
    if (format == GridExportFormat::SurferGrd)
    {
        // N-53: save_surfer_grd decodes its path as UTF-8; path.string() is the ANSI code page on Windows.
        const auto u8 = path.u8string();
        return gs::io::save_surfer_grd(g, std::string(u8.begin(), u8.end()), gs::io::SurferGrdFormat::Surfer7Binary,
                                       job);
    }
    gs::io::GridFormat f = gs::io::GridFormat::GeoTiff;
    if (format == GridExportFormat::EsriAscii) f = gs::io::GridFormat::EsriAscii;
    if (format == GridExportFormat::Vtk) f = gs::io::GridFormat::Vtk;
    return gs::io::save_grid(g, path, f, job);
#else
    return not_implemented("grid export without gs_io");
#endif
}

}  // namespace gw::app
