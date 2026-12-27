#pragma once
// =============================================================================
//  gs_io/gdal_grids.hpp — GDAL-backed grid codec registry (Task T-024,
//  WS-03, Milestone M1). Spec: Doc 04 §3 (Grid Export), Doc 07 T-024.
//
//  Supported interchange formats (all accessed through one registry):
//
//    GeoTiff, NetCdf, Hdf5, UsgsDem, EsriAscii (ASC), EsriFloat (FLT),
//    EsriGrid (ADF coverage directory), Bil, Bip, Bsq, Ers, Gxf, ZMap,
//    Vtk (legacy VTK rectilinear grid), Stl (3D surface mesh), Raw.
//
//  Write strategy
//  --------------
//    * GeoTiff / NetCdf / Bil / Bip / Bsq / Ers / EsriAscii / EsriFloat /
//      ZMap  -> written natively through GDAL (driver Create/CreateCopy).
//    * Hdf5 (float64 N-D dataset "z", with optional geo-transform and CRS
//      attributes), UsgsDem (USGS 1-degree / 7.5-minute ASCII DEM A record +
//      profiles), EsriGrid (Arc/Info binary grid coverage: hdr.adf,
//      dblbnd.adf, sta.adf, w001001.adf, w001001x.adf, prj.adf), Gxf
//      (Geosoft Grid eXchange Format #GRID), Vtk (ASCII legacy VTK
//      RECTILINEAR_GRID) and Stl (binary STL terrain mesh) are written by
//      the native encoders in this module because the linked GDAL build
//      has no create capability for them (read-only or absent drivers).
//    * Raw writes headerless little-endian float64 row-major data.
//
//  Read strategy
//  -------------
//    Every format is read through GDAL auto-detection (GDALOpenEx with
//    raster flag); the HDF5 reader falls back to the GDAL HDF5 subdataset
//    syntax when the root group is not directly readable.
//
//  Axis conventions
//  ----------------
//    Grid2D: row 0 is ymin (bottom); col 0 is xmin (left). GDAL / all
//    interchange formats store row 0 at the top (ymax). Conversion is
//    performed on every load and save so both worlds stay consistent.
//
//  Blanks / nodata
//  ---------------
//    GDAL nodata values (or NaN / +/-inf) become kNoDataValue on load.
//    On save, kNoDataValue / NaN nodes are written as the format's nodata
//    value (or NaN for formats that store float64 directly).
//
//  Sidecar propagation (`.gsr2` / `.prj` / `.aux.xml`)
//  ---------------------------------------------------
//    * When Grid2D::crs_wkt is non-empty, save_grid() embeds the CRS in the
//      raster formats that support it and additionally writes the sidecar
//      files requested by SaveOptions::sidecars next to the output file:
//        `.prj`      ESRI WKT1 (via gs_crs sidecar serializer)
//        `.gsr2`     versioned JSON spatial reference sidecar
//        `.aux.xml`  GDAL PAM XML <SRS> sidecar (also written for GeoTIFF
//                    with an XML-escaped WKT2 SRS)
//    * On load, if the raster has no embedded CRS, the loader probes the
//      sidecars in priority order `.gsr2`, `.prj`, `.aux.xml` (same stem as
//      the raster file) and parses the CRS through PROJ. For ADF the
//      `prj.adf` file inside the coverage is used.
//
//  Non-uniform grid export warning
//  -------------------------------
//    ASC and FLT require square cells. Saving a grid with dx != dy emits a
//    warning (SaveOptions::warn_non_uniform == true by default). With
//    SaveOptions::strict_uniform the save is rejected with InvalidArgument
//    instead; with warn_non_uniform == false the warning is suppressed.
//
//  Thread safety: all functions are reentrant; GDAL registration is guarded
//  by std::call_once. JobContext cancellation and progress are honoured.
// =============================================================================

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gs::io {

// --- Supported grid formats ---------------------------------------------------
enum class GridFormat : std::uint8_t {
    Auto = 0,
    GeoTiff,
    NetCdf,
    Hdf5,
    UsgsDem,
    EsriAscii,   // .asc
    EsriFloat,   // .flt + .hdr
    EsriGrid,    // .adf coverage directory
    Bil,         // ESRI band interleaved by line
    Bip,         // ESRI band interleaved by pixel
    Bsq,         // ESRI band sequential
    Ers,         // ERMapper ERS
    Gxf,         // Geosoft Grid eXchange Format
    ZMap,        // ZMap Plus
    Vtk,           // legacy VTK rectilinear / structured grid
    Stl,           // binary STL terrain mesh
    Raw,           // headerless little-endian float64 (+ optional .hdr)
    GeosoftBinary, // Geosoft binary .grd (512-byte header)
    Cps3,          // CPS-3 ASCII grid (FSASCI / FSLIMI / FSNROW)
    SrtmHgt        // SRTM 16-bit big-endian .hgt (1201x1201 / 3601x3601)
};

// Canonical lower-case format name ("geotiff", "netcdf", "asc", ...).
[[nodiscard]] const char* grid_format_name(GridFormat format) noexcept;

// Canonical file extension without dot ("tif", "nc", "asc", "flt", "adf",
// "bil", "bip", "bsq", "ers", "gxf", "zmap", "vtk", "stl", "raw", ...).
[[nodiscard]] const char* grid_format_extension(GridFormat format) noexcept;

// Lenient parser: accepts names, extensions and common aliases
// ("GTiff", "tif", "TIFF", "netCDF", "nc", "HDF5", "h5", "USGS DEM",
//  "dem", "AAIGrid", "Esri ASCII", "EHdr", "ENVI", "BIL", "ZMap",
//  "VTK", "STL", "RAW", ...). Returns nullopt when unrecognised.
[[nodiscard]] std::optional<GridFormat> parse_grid_format(std::string_view name) noexcept;

// Detects the format from a file path extension (case-insensitive).
// Returns nullopt when the extension is not a grid format.
[[nodiscard]] std::optional<GridFormat> grid_format_from_path(
    const std::filesystem::path& path) noexcept;

// True when the format stores values as float64 (no precision loss).
[[nodiscard]] bool grid_format_preserves_double(GridFormat format) noexcept;

// True when the format requires uniform (square) cells and therefore emits
// the non-uniform warning on save.
[[nodiscard]] bool grid_format_requires_uniform_cells(GridFormat format) noexcept;

// --- Diagnostics -------------------------------------------------------------
struct GridCodecWarning {
    std::string code;     // e.g. "NonUniformCells"
    std::string message;  // human readable text
};

struct GridCodecReport {
    GridFormat format{GridFormat::Auto};
    std::uint64_t rows{0};
    std::uint64_t cols{0};
    std::uint64_t nodata_nodes{0};
    bool has_crs{false};
    std::string crs_source;   // "embedded", "gsr2", "prj", "aux.xml", "prj.adf", ""
    std::vector<GridCodecWarning> warnings;
};

// --- Save options ------------------------------------------------------------
struct GridSaveOptions {
    // CRS sidecar files to write next to the output file (in addition to any
    // CRS embedded in the raster). Ignored when grid.crs_wkt is empty.
    bool write_prj{true};      // <stem>.prj   (ESRI WKT1)
    bool write_gsr2{true};     // <stem>.gsr2  (versioned JSON)
    bool write_aux_xml{true};  // <stem>.aux.xml (PAM <SRS>)

    // Non-uniform cell warning for ASC / FLT.
    bool warn_non_uniform{true};
    bool strict_uniform{false};  // reject ASC/FLT save when dx != dy

    // Tolerances: relative difference between dx and dy above which cells
    // are considered non-uniform.
    double uniform_tolerance{1e-9};

    // Z range written into the native GeoTIFF/DEM/STL/GXF headers. When false
    // (default) the extents are recomputed from the data on save.
    bool use_stored_extents{false};

    // NetCDF / GeoTIFF write options.
    int deflate_level{6};  // 0 = uncompressed
    bool tiled{false};
};

// --- Registry -----------------------------------------------------------------

// Ensures GDAL drivers are registered (process-wide, thread-safe, idempotent).
void ensure_gdal_registered();

// Loads a grid from any supported format. Format is auto-detected from the
// file content (GDAL) with path extension fallback. Propagates CRS from
// embedded metadata or sidecars (.gsr2, .prj, .aux.xml, or prj.adf for ADF).
[[nodiscard]] core::Result<core::Grid2D> load_grid(const std::filesystem::path& path,
                                                   core::JobContext& job,
                                                   GridCodecReport* report = nullptr);

// Loads a grid using an explicit format (overrides detection).
[[nodiscard]] core::Result<core::Grid2D> load_grid_as(const std::filesystem::path& path,
                                                      GridFormat format,
                                                      core::JobContext& job,
                                                      GridCodecReport* report = nullptr);

// Loads a headerless RAW little-endian float64 grid using explicit geometry.
[[nodiscard]] core::Result<core::Grid2D> load_raw_grid(const std::filesystem::path& path,
                                                       const core::GridGeometry& geom,
                                                       core::JobContext& job,
                                                       GridCodecReport* report = nullptr);

// Saves a grid in the given format. Format::Auto resolves from the path
// extension (UnsupportedFormat when it cannot be determined).
// Writes the requested CRS sidecars next to `path` when grid.crs_wkt is set.
// Returns warnings in `report` (non-uniform ASC/FLT) and fails with
// AllNoDataGrid when no node holds a finite non-nodata value.
[[nodiscard]] core::Result<void> save_grid(const core::Grid2D& grid,
                                           const std::filesystem::path& path,
                                           GridFormat format,
                                           core::JobContext& job,
                                           const GridSaveOptions& options = {},
                                           GridCodecReport* report = nullptr);

// Convenience overload: Auto format from path extension.
[[nodiscard]] core::Result<void> save_grid(const core::Grid2D& grid,
                                           const std::filesystem::path& path,
                                           core::JobContext& job,
                                           const GridSaveOptions& options = {},
                                           GridCodecReport* report = nullptr);

// Sniffs the format of a file without reading the data (extension + magic).
[[nodiscard]] core::Result<GridFormat> detect_grid_format(const std::filesystem::path& path);

// Probes the CRS sidecars for a raster path in priority order .gsr2, .prj,
// .aux.xml (and prj.adf inside a .adf coverage directory). Returns the
// canonical WKT2 text and the source tag (both empty when none found).
struct GridSidecarCrs {
    std::string crs_wkt;
    std::string source;  // "gsr2", "prj", "aux.xml", "prj.adf", or ""
};
[[nodiscard]] GridSidecarCrs find_sidecar_crs(const std::filesystem::path& raster_path);

}  // namespace gs::io
