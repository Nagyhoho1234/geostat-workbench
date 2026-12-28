#pragma once
// =============================================================================
//  gw/app/grid_builder.hpp — grid definitions from a data extent (wave 4)
// =============================================================================
//  Shared by the "New grid definition" dialog (gw_ui) and `gwb grid create`.
//  Qt-free. Conventions (docs/conventions.md §4, provisional decision E-G-2):
//
//  * The extent is [min - margin, max + margin] per axis.
//  * By cell size: n = ceil(width / size) (at least 1); the cells cover the
//    extent and the grid is centred on it, so the first cell centre is
//    centre - (n - 1) / 2 * size.
//  * By counts: size = width / n, first centre = min + size / 2 (the cells
//    tile the extent exactly). A zero width gives size 1 (or the margin).
//  * 2D: nz = 1, zsiz = 1, zmn = the middle of the data's Z range (0 when the
//    data have no Z column), so 2D data lie on the grid's only layer.
// =============================================================================

#include "gw/model/dataset.hpp"
#include "gw/model/grid.hpp"

#include <array>
#include <cstdint>

namespace gw::app {

struct Extent3 {
    std::array<double, 3> min{0.0, 0.0, 0.0};
    std::array<double, 3> max{0.0, 0.0, 0.0};
    bool has_z = false;   // the data have a Z column
};

// Bounding box of the X/Y(/Z) role columns (NaN rows ignored). Fails with
// InvalidArgument "gw.app.no_coordinates" when X or Y is missing or empty.
[[nodiscard]] Result<Extent3> dataset_extent(const Dataset&);

struct GridSpec {
    enum class Mode : std::uint8_t { CellSize, Counts };
    Mode mode = Mode::CellSize;
    bool three_d = false;
    std::array<double, 3> cell_size{1.0, 1.0, 1.0};          // Mode::CellSize
    std::array<std::int64_t, 3> counts{10, 10, 1};           // Mode::Counts
    double margin = 0.0;                                     // added on every side (x, y and, in 3D, z)
};

// Fails with InvalidArgument "gw.app.bad_grid_spec" for non-positive sizes or counts.
[[nodiscard]] Result<GridDef> grid_from_extent(const Extent3&, const GridSpec&);

}  // namespace gw::app
