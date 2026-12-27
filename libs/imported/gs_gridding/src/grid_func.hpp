#pragma once
// =============================================================================
//  gs_gridding/grid_func.hpp -- Task T-046: Grid from Function  Z = f(X, Y)
//
//  Spec references: Docs/03_MATHEMATICAL_SPEC.md (Appendix A / Ch. 4),
//  Docs/02_ARCHITECTURE_AND_CONTRACTS.md (gs_gridding depends on gs_expr).
//
//  Model
//    The Appendix A expression is parsed and compiled once into gs::expr
//    bytecode. Every grid node (r, c) is evaluated at
//        X = geom.x_at(c),   Y = geom.y_at(r)
//    following the gs::core::Grid2D convention (row 0 = ymin, col 0 = xmin).
//    Only the coordinate variables X and Y (plus the expression constants
//    PI / E / TRUE / FALSE / NODATA) may appear in the expression; any other
//    identifier is rejected at creation time with InvalidArgument.
//
//  NoData
//    A node whose evaluation returns kNoDataValue, a non-finite number, or a
//    domain error (when nodata_on_domain_error is true) is stored as
//    kNoDataValue. A non-numeric result (string) is an InvalidArgument error.
//
//  Results are deterministic (single-threaded sweep, row-major order).
// =============================================================================

#include "../../gs_expr/src/vm.hpp"

#include <gs/core/grid2d.hpp>
#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;
using gs::core::Result;

// -----------------------------------------------------------------------------
//  Configuration
// -----------------------------------------------------------------------------
struct FuncGridConfig {
    std::string expression;              // Appendix A expression in X and Y
    std::string crs_wkt;                 // optional CRS copied onto the grid
    bool nodata_on_domain_error{true};   // domain errors -> NoData instead of Error
};

// Validates that the expression is non-empty and syntactically well-formed and
// references only X / Y / expression constants. Returns InvalidArgument with a
// descriptive message otherwise.
[[nodiscard]] Result<void> validate_func_grid_config(const FuncGridConfig& cfg);

// -----------------------------------------------------------------------------
//  Evaluator
// -----------------------------------------------------------------------------
class FuncGridder {
public:
    FuncGridder() = default;

    // Compiles the expression once. On failure returns ParseError (syntax) or
    // InvalidArgument (unknown variables / invalid options).
    [[nodiscard]] static Result<FuncGridder> create(std::string_view expression,
                                                    bool nodata_on_domain_error = true);
    [[nodiscard]] static Result<FuncGridder> create(const FuncGridConfig& cfg);

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] const std::string& expression() const noexcept { return expression_; }
    [[nodiscard]] const std::vector<std::string>& variables() const noexcept {
        return prog_.variable_names;
    }
    [[nodiscard]] bool uses_x() const noexcept {
        return prog_.variable_slot("X") >= 0;
    }
    [[nodiscard]] bool uses_y() const noexcept {
        return prog_.variable_slot("Y") >= 0;
    }

    // Evaluates f(x, y) at one point. Returns kNoDataValue for non-finite input
    // coordinates, non-finite results, or NoData; errors only when not ready,
    // when the expression yields a non-number, or on a domain error with
    // nodata_on_domain_error == false.
    [[nodiscard]] Result<double> evaluate(double x, double y) const;

    // Batch evaluation at arbitrary points (same NoData rule per point).
    // Cancellation is checked every 256 points; progress is reported as
    // "grid_from_function".
    [[nodiscard]] Result<std::vector<double>>
    evaluate_batch(std::span<const Point2D> points, JobContext* job = nullptr) const;

    // Rasterizes the function on `geom`. Node (r, c) is evaluated at
    // (geom.x_at(c), geom.y_at(r)). The returned grid carries crs_wkt_ and
    // refreshed extents.
    [[nodiscard]] Result<Grid2D> grid(const GridGeometry& geom,
                                      JobContext* job = nullptr) const;

private:
    [[nodiscard]] double evaluate_unchecked(double x, double y) const noexcept;

    FuncGridConfig cfg_{};
    std::string expression_;
    gs::expr::CompiledExpr prog_{};
    int x_slot_{-1};
    int y_slot_{-1};
    std::vector<gs::expr::ExprValue> base_slots_;
    bool ready_{false};
};

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
[[nodiscard]] Result<double> eval_function_point(const FuncGridder& gridder,
                                                 Point2D point);

[[nodiscard]] Result<Grid2D> grid_from_function(std::string_view expression,
                                                const GridGeometry& geom,
                                                JobContext* job = nullptr);

[[nodiscard]] Result<Grid2D> grid_from_function(const FuncGridConfig& cfg,
                                                const GridGeometry& geom,
                                                JobContext* job = nullptr);

} // namespace gs::gridding
