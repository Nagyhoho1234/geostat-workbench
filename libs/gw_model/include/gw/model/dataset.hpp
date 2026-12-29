#pragma once
// =============================================================================
//  gw/model/dataset.hpp — contract C2: point data, weights, transforms
// =============================================================================
//  Points are always 3D-capable: a dataset without a Z role is 2D. Declustering
//  weights and normal-score tables live with the data, so every consumer
//  (native engines, GSLIB forms via the binder, the gridding adapter) reads the
//  same values — link 3 of docs/plan.md §2.5.
// =============================================================================

#include "gw/model/crs.hpp"
#include "gw/model/ids.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gw {

enum class ColumnRole : std::uint8_t { X, Y, Z, Variable, Weight, Secondary, Other };

struct Column {
    std::string name;
    std::vector<double> values;  // NaN = missing (GSLIB trimming limits are applied on import)
};

// One declustering result (cell/polygonal, native or GSLIB declus).
struct WeightSet {
    std::string name;
    std::vector<double> w;                 // one per row; normalised to mean 1 (GSLIB convention)
    std::optional<ObjectId> producer;      // DeclusterResult or RunRecord that made it
};

// Score transform lookup (normal score, log). Same content as a GSLIB .trn file.
struct TransformTable {
    enum class Kind : std::uint8_t { NormalScore, Log };
    Kind kind = Kind::NormalScore;
    std::string source_variable;                 // column name in the dataset
    std::optional<std::string> weight_set;       // WeightSet used for the cdf, if any
    std::vector<std::pair<double, double>> table;  // (z, y) sorted ascending by z
    struct Tail {
        int option = 1;          // GSLIB ltail/utail: 1 linear, 2 power, 4 hyperbolic (upper)
        double param = 1.0;      // ltpar/utpar
    };
    Tail lower, upper;
    double zmin = 0.0, zmax = 0.0;  // tail extrapolation limits
};

struct Dataset {
    std::string name;
    std::vector<Column> columns;
    // X, Y, Z: at most one column each. Variable, Weight, Secondary: any number.
    std::map<ColumnRole, std::vector<std::size_t>> roles;
    std::vector<WeightSet> weights;                 // declustering weights live with the data
    std::vector<Ref<TransformTable>> transforms;    // tables built from this dataset
    // Subtracted from coordinates when exporting GeoEAS for GSLIB (float32 safety);
    // added back on import of GSLIB outputs.
    std::optional<std::array<double, 3>> origin_shift;
    // D47: the CRS of the coordinates (a label; nothing is reprojected). Empty = unknown.
    Crs crs;

    [[nodiscard]] bool is3d() const noexcept;
    [[nodiscard]] std::size_t row_count() const noexcept;
    [[nodiscard]] const Column* column(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::size_t> column_index(std::string_view name) const noexcept;
    [[nodiscard]] const WeightSet* weight_set(std::string_view name) const noexcept;
};

}  // namespace gw
