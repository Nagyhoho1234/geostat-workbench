#pragma once
// =============================================================================
//  gw/model/grid.hpp — contract C2: one grid definition for 2D grids and 3D
//  block models, plus realization stacks
// =============================================================================
//  GSLIB-compatible geometry: (xmn, ymn, zmn) is the centre of the first cell,
//  x varies fastest, then y, then z (then realization). A 2D grid has nz = 1.
//  Conversions to Gridding Studio's 2D GridGeometry are exact: node (i, j) of
//  gs::core::GridGeometry = cell centre (i, j) here.
//
//  Provenance (what a grid was computed from) is stored by the Project per
//  object (Project::dependencies_of), not inside the value types.
// =============================================================================

#include "gw/model/crs.hpp"
#include "gw/model/ids.hpp"

#include "gs/core/grid2d.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace gw {

struct GridDef {
    // N-21: validate() and the decoders keep cell_count() at or below this, so
    // cell_count() * 8 (bytes of a float64 band) cannot overflow.
    static constexpr std::int64_t kMaxCells = INT64_MAX / 8;
    std::int64_t nx = 1, ny = 1, nz = 1;
    double xmn = 0.0, ymn = 0.0, zmn = 0.0;   // centre of the first cell
    double xsiz = 1.0, ysiz = 1.0, zsiz = 1.0;
    double azimuth = 0.0;                       // reserved for rotated grids; must be 0 in v1

    [[nodiscard]] bool is2d() const noexcept { return nz == 1; }
    [[nodiscard]] std::int64_t cell_count() const noexcept { return nx * ny * nz; }
    // Linear index, GSLIB order: ix + nx*(iy + ny*iz). All indices zero-based.
    [[nodiscard]] std::int64_t index(std::int64_t ix, std::int64_t iy, std::int64_t iz = 0) const noexcept {
        return ix + nx * (iy + ny * iz);
    }
    [[nodiscard]] Result<void> validate() const;   // sizes > 0, finite, azimuth == 0
    // Exact for nz == 1; fails with InvalidArgument otherwise.
    [[nodiscard]] Result<gs::core::GridGeometry> to_gs2d() const;
    [[nodiscard]] static GridDef from_gs2d(const gs::core::GridGeometry&);
    // D-10: the inverse of to_gs2d() also for one column or row, where GridGeometry
    // has no spacing (the caller gives the cell size used then), and with the z
    // origin of the 2D grid, which GridGeometry does not carry.
    [[nodiscard]] static GridDef from_gs2d(const gs::core::GridGeometry&, double single_xsiz, double single_ysiz,
                                           double zmn);
    friend bool operator==(const GridDef&, const GridDef&) = default;
};

// Estimate, variance, E-type, probability, … : one or more named float64 bands.
struct Grid {
    GridDef def;
    std::vector<std::string> band_names;          // e.g. {"estimate", "variance"}
    std::vector<std::vector<double>> bands;       // each def.cell_count() long; NaN = no data
    // Optional band metadata (M3): band name -> one line saying what the values
    // mean, e.g. the std-dev convention of a kriging variance or the source file
    // of an imported grid. Entries for names that are not bands are ignored.
    // Stored in the .gwgrid header ("band_notes", additive; absent = none).
    std::map<std::string, std::string, std::less<>> band_notes;
    // D47: the CRS of the grid coordinates (a label). Stored in the .gwgrid header
    // ("crs", additive; absent = none). Results inherit their inputs' CRS.
    Crs crs;

    [[nodiscard]] Result<void> validate() const;  // band count/sizes consistent
    [[nodiscard]] const std::vector<double>* band(std::string_view name) const noexcept;
    [[nodiscard]] std::string_view band_note(std::string_view name) const noexcept;   // "" = none
};

// Realizations (sgsim/sisim/native simulation). Stored as one float32 file,
// realization-major, memory-mapped; the in-memory object is a handle.
class GridStack {
public:
    GridStack() = default;
    // Creates/opens the backing file. 'storage' lives inside the project (grids/<id>.gwgrid).
    [[nodiscard]] static Result<GridStack> create(const GridDef&, std::int64_t nreal,
                                                  const std::filesystem::path& storage);
    [[nodiscard]] static Result<GridStack> open(const std::filesystem::path& storage);

    [[nodiscard]] const GridDef& def() const noexcept { return def_; }
    [[nodiscard]] std::int64_t realizations() const noexcept { return nreal_; }
    [[nodiscard]] const std::filesystem::path& storage() const noexcept { return storage_; }

    // Read/write one realization (def().cell_count() values, NaN = no data).
    [[nodiscard]] Result<std::vector<float>> read(std::int64_t ireal) const;
    [[nodiscard]] Result<void> write(std::int64_t ireal, std::span<const float> values);
    // Per-node ensemble statistics (cached after first computation).
    [[nodiscard]] Result<Grid> summary(JobContext&) const;   // bands: mean, variance

private:
    GridDef def_;
    std::int64_t nreal_ = 0;
    std::filesystem::path storage_;
};

}  // namespace gw
