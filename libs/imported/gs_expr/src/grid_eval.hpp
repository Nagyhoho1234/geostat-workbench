#pragma once
// =============================================================================
//  gs_expr/grid_eval.hpp — Vectorized parallel Grid Math evaluator (Task T-011,
//  Spec Appendix A & Ch. 7 "Grid Math").
//
//  Evaluates compiled Appendix A expressions over 2D grids (binding X, Y, and
//  arbitrary named input grids A, B, C, ...) using cache-tiled numeric SIMD
//  kernels parallelized across core::JobScheduler.
//
//  Performance target: 10M-cell Grid Math expression < 200 ms.
// =============================================================================

#include "vm.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::expr {

// How input grid NoData nodes are handled during Grid Math evaluation.
enum class GridNoDataPolicy : uint8_t {
    // Keep kNoDataValue as-is: arithmetic propagates NoData, while isnodata(A)
    // and IF(isnodata(A), ..., ...) can inspect and replace it explicitly.
    KeepNoData = 0,
    // Replace input grid NoData nodes with `nodata_remap_value` before evaluation.
    RemapToValue = 1
};

struct GridBinding {
    std::string name;               // e.g. "A", "B", "Z" (case-insensitive)
    const core::Grid2D* grid{nullptr};
};

struct GridEvalOptions {
    // Output grid geometry. If unset, inherits geometry from the first bound grid.
    std::optional<core::GridGeometry> output_geom{};
    GridNoDataPolicy nodata_policy{GridNoDataPolicy::KeepNoData};
    double nodata_remap_value{0.0};
    bool nodata_on_domain_error{true};
    uint64_t rng_seed{0x9E3779B97F4A7C15ULL};
    // Worker thread cap (0 => hardware concurrency).
    uint32_t max_threads{0};
    // Optional job context for cancellation & progress reporting.
    core::JobContext* job{nullptr};
};

// Evaluate an already-compiled expression over bound grids.
[[nodiscard]] core::Result<core::Grid2D> eval_grid(
    const CompiledExpr& prog,
    std::span<const GridBinding> bindings,
    const GridEvalOptions& opts = {});

// Convenience: parse + compile + evaluate Grid Math expression.
[[nodiscard]] core::Result<core::Grid2D> eval_grid(
    std::string_view expression,
    std::span<const GridBinding> bindings,
    const GridEvalOptions& opts = {});

}  // namespace gs::expr
