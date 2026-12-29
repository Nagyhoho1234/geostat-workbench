#include "gw/app/grid_import.hpp"

#include "gw/app/crs_tools.hpp"
#include "gw/app/vector_import.hpp"

#include "gw/model/geoeas.hpp"
#include "gw/model/utf8_path.hpp"

#if defined(GW_APP_HAVE_GS_IO)
#include "gdal_grids.hpp"
#include "surfer_grd.hpp"
#include "gs/core/grid2d.hpp"
#include "gs/core/types.hpp"
#endif

#include <cmath>
#include <limits>

namespace gw::app {

namespace {

const char* format_label(GridExportFormat f) {
    switch (f) {
        case GridExportFormat::GeoEas: return "GeoEAS";
        case GridExportFormat::SurferGrd: return "Surfer grid";
        case GridExportFormat::GeoTiff: return "GeoTIFF";
        case GridExportFormat::EsriAscii: return "ESRI ASCII";
        case GridExportFormat::Vtk: return "VTK";
        default: return "grid";
    }
}

}  // namespace

bool import_format_available(GridExportFormat f) noexcept { return export_format_available(f); }

Result<GridImport> import_grid(const std::filesystem::path& path, const GridImportOptions& opt) {
    GridExportFormat format = opt.format;
    if (format == GridExportFormat::Auto) {
        auto f = export_format_for(path);
        if (!f) return f.error();
        format = *f;
    }
    GridImport out;
    out.format = format;
    const std::string note = std::string("imported from ") + utf8_of(path.filename()) + " (" + format_label(format) + ")";
    if (format == GridExportFormat::GeoEas) {
        if (!opt.geoeas_def)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.app.missing_input",
                                 "a GeoEAS grid file has no geometry: choose a grid definition");
        auto g = geoeas::read_grid(path, *opt.geoeas_def);
        if (!g) return g.error();
        out.grid = std::move(*g);
        for (const auto& b : out.grid.bands)
            for (double v : b) out.blank_cells += std::isfinite(v) ? 0u : 1u;
        for (const auto& n : out.grid.band_names) out.grid.band_notes[n] = note;
        return out;
    }
    if (!import_format_available(format))
        return make_gw_error(ErrorCode::InvalidArgument, kNotImplemented, "this grid format is not available in this build");
#if defined(GW_APP_HAVE_GS_IO)
    configure_gdal_proj();
    JobContext job;
    Result<gs::core::Grid2D> loaded = format == GridExportFormat::SurferGrd
                                          ? gs::io::load_surfer_grd(utf8_of(path), job)
                                          : gs::io::load_grid(path, job);
    if (!loaded) return loaded.error();
    const gs::core::Grid2D& g = *loaded;
    if (!g.geom.is_valid())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.app.bad_grid", "the grid file has no valid geometry");
    // One row or column: GridGeometry has no spacing on that axis; use the other one.
    const double dx = g.geom.dx(), dy = g.geom.dy();
    out.grid.def = GridDef::from_gs2d(g.geom, dy > 0.0 ? dy : 1.0, dx > 0.0 ? dx : 1.0, 0.0);
    if (auto v = out.grid.def.validate(); !v) return v.error();
    std::vector<double> band(g.z.size());
    for (std::size_t i = 0; i < g.z.size(); ++i) {
        const double v = g.z[i];
        // The Surfer rule: a value at or above the blank value is blank (also when a
        // float32 format such as VTK rounded 1.70141e38 up).
        if (!std::isfinite(v) || std::abs(v) >= 0.99999 * gs::core::kNoDataValue) {
            band[i] = std::numeric_limits<double>::quiet_NaN();
            ++out.blank_cells;
        } else {
            band[i] = v;
        }
    }
    const std::string name = opt.band.empty() ? std::string("value") : opt.band;
    out.grid.band_names = {name};
    out.grid.bands = {std::move(band)};
    out.grid.band_notes[name] = note;
    out.crs_wkt = g.crs_wkt;
    out.grid.crs = crs_from_wkt(g.crs_wkt);   // D47
    if (auto v = out.grid.validate(); !v) return v.error();
    return out;
#else
    (void)path;
    return not_implemented("grid import without gs_io");
#endif
}

}  // namespace gw::app
