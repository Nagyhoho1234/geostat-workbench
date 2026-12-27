#pragma once
// =============================================================================
//  geoeas.hpp — GeoEAS / GSLIB text codec for points and grids (WS6)
// =============================================================================
//  This is the session path for GeoEAS files (docs/plan.md §4.3): the binder
//  exports points with it, the importers read GSLIB outputs with it.
//
//  NOTE: lives under src/ because the contract headers are frozen; requested
//  for promotion to the public include tree as gw/model/geoeas.hpp (CCR).
//
//  Format: line 1 title; line 2 starts with nvar (GSLIB programs may append
//  grid sizes, kept in 'header_extra'); nvar lines of variable names; then
//  free-format numbers, nvar per record (a record may span lines, as
//  Fortran list-directed input allows). Fortran 'D' exponents are accepted.
//
//  Missing values (docs/conventions.md §1): values equal to one of the UNEST
//  codes, or outside the trimming limits [tmin, tmax), become NaN on read.
//  NaN is written as the chosen UNEST code.
//
//  Origin shift: GSLIB reads float32 in places, so coordinates are exported
//  relative to Dataset::origin_shift and the shift is added back on import.
//  Grid files carry no coordinates; the binder shifts GridDef::xmn/ymn/zmn.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/grid.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gw::geoeas {

struct Table {
    std::string title;
    std::vector<std::string> header_extra;   // tokens after nvar on line 2
    std::vector<std::string> names;
    std::vector<std::vector<double>> columns;   // names.size() columns, same length
    [[nodiscard]] std::size_t rows() const noexcept { return columns.empty() ? 0 : columns.front().size(); }
};

struct ReadOptions {
    std::vector<double> unest;    // exact codes mapped to NaN (e.g. -999, -99)
    double tmin = -1.0e21;        // GSLIB trimming limits: values < tmin or >= tmax are missing
    double tmax = 1.0e21;
};

struct WriteOptions {
    double unest = -999.0;        // written for NaN
    int precision = 10;           // significant digits (%.*g)
};

// ---- raw tables -----------------------------------------------------------------
[[nodiscard]] Result<Table> parse(std::string_view text, const ReadOptions& = {});
[[nodiscard]] Result<Table> read(const std::filesystem::path&, const ReadOptions& = {});
[[nodiscard]] std::string format(const Table&, const WriteOptions& = {});
[[nodiscard]] Result<void> write(const std::filesystem::path&, const Table&, const WriteOptions& = {});

// ---- points -----------------------------------------------------------------------
// Builds a Dataset from a table. Column indices are 0-based into the file.
struct PointSpec {
    std::optional<std::size_t> x, y, z;
    std::vector<std::size_t> variables;        // empty: every column that is not x/y/z
    std::optional<std::array<double, 3>> origin_shift;   // added to x/y/z and stored on the dataset
    std::string name;                          // empty: the file title
};
[[nodiscard]] Result<Dataset> to_dataset(const Table&, const PointSpec&);
[[nodiscard]] Result<Dataset> read_points(const std::filesystem::path&, const PointSpec&, const ReadOptions& = {});

// Exports the chosen dataset columns (all columns when empty) in that order;
// X/Y/Z role columns have Dataset::origin_shift subtracted. 'weight_sets'
// appends named WeightSets as extra columns. The returned table's column
// order is what GSLIB column numbers (1-based) refer to.
struct PointExport {
    std::vector<std::size_t> columns;
    std::vector<std::string> weight_sets;
    bool apply_origin_shift = true;
    std::string title;                         // empty: the dataset name
};
[[nodiscard]] Result<Table> from_dataset(const Dataset&, const PointExport& = {});
[[nodiscard]] Result<void> write_points(const std::filesystem::path&, const Dataset&, const PointExport& = {},
                                        const WriteOptions& = {});

// ---- grids --------------------------------------------------------------------------
// Every column becomes a band; rows must equal def.cell_count() (GSLIB order:
// x fastest, then y, then z).
[[nodiscard]] Result<Grid> to_grid(const Table&, const GridDef&);
[[nodiscard]] Result<Grid> read_grid(const std::filesystem::path&, const GridDef&, const ReadOptions& = {});
[[nodiscard]] Result<Table> from_grid(const Grid&, std::string title = {});
[[nodiscard]] Result<void> write_grid(const std::filesystem::path&, const Grid&, const WriteOptions& = {});

// Realizations (sgsim, sisim, …): column 'column' holds nreal blocks of
// def.cell_count() values, realization-major. Written into a new GridStack
// at 'storage'. nreal = 0 infers the count from the row count.
[[nodiscard]] Result<GridStack> read_realizations(const std::filesystem::path&, const GridDef&, std::int64_t nreal,
                                                  std::size_t column, const std::filesystem::path& storage,
                                                  const ReadOptions& = {});

}  // namespace gw::geoeas
