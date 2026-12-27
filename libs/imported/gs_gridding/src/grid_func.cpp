// =============================================================================
//  gs_gridding/grid_func.cpp -- Task T-046 implementation: Grid from Function
//  Z = f(X, Y) via the gs_expr (T-010/T-011) bytecode VM.
//
//  Spec reference: Docs/03_MATHEMATICAL_SPEC.md Appendix A (expression DSL).
// =============================================================================

#include "grid_func.hpp"

#include "../../gs_expr/src/grid_eval.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

namespace {

[[nodiscard]] bool is_allowed_variable(std::string_view name) noexcept {
    return name == "X" || name == "Y" || name == "PI" || name == "E" ||
           name == "TRUE" || name == "FALSE" || name == "NODATA";
}

[[nodiscard]] Result<void> check_variables(const gs::expr::CompiledExpr& prog) {
    for (const std::string& name : prog.variable_names) {
        if (!is_allowed_variable(name)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "Grid from Function allows only X and Y variables; "
                                        "found unbound variable '" + name + "'",
                                        name);
        }
    }
    return gs::core::ok_result();
}

} // namespace

// -----------------------------------------------------------------------------
//  Configuration validation
// -----------------------------------------------------------------------------
Result<void> validate_func_grid_config(const FuncGridConfig& cfg) {
    if (cfg.expression.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Function expression must not be empty");
    }
    auto compiled = gs::expr::compile(cfg.expression);
    if (!compiled) {
        return gs::core::make_error(gs::core::ErrorCode::ParseError,
                                    "Grid from Function expression failed to compile: " +
                                        compiled.error().message,
                                    cfg.expression);
    }
    return check_variables(*compiled);
}

// -----------------------------------------------------------------------------
//  Evaluator
// -----------------------------------------------------------------------------
Result<FuncGridder> FuncGridder::create(std::string_view expression,
                                        bool nodata_on_domain_error) {
    FuncGridConfig cfg{};
    cfg.expression = std::string(expression);
    cfg.nodata_on_domain_error = nodata_on_domain_error;
    return create(cfg);
}

Result<FuncGridder> FuncGridder::create(const FuncGridConfig& cfg) {
    if (cfg.expression.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Function expression must not be empty");
    }
    auto compiled = gs::expr::compile(cfg.expression);
    if (!compiled) {
        return gs::core::make_error(gs::core::ErrorCode::ParseError,
                                    "Grid from Function expression failed to compile: " +
                                        compiled.error().message,
                                    cfg.expression);
    }
    if (auto r = check_variables(*compiled); !r) return r.error();

    FuncGridder g;
    g.cfg_ = cfg;
    g.expression_ = cfg.expression;
    g.prog_ = std::move(*compiled);
    g.x_slot_ = g.prog_.variable_slot("X");
    g.y_slot_ = g.prog_.variable_slot("Y");
    g.base_slots_.resize(g.prog_.variable_names.size(), gs::expr::ExprValue(0.0));
    for (std::size_t i = 0; i < g.prog_.variable_names.size(); ++i) {
        const std::string& name = g.prog_.variable_names[i];
        if (name == "PI") g.base_slots_[i] = gs::expr::ExprValue(std::numbers::pi_v<double>);
        else if (name == "E") g.base_slots_[i] = gs::expr::ExprValue(std::numbers::e_v<double>);
        else if (name == "TRUE") g.base_slots_[i] = gs::expr::ExprValue(1.0);
        else if (name == "FALSE") g.base_slots_[i] = gs::expr::ExprValue(0.0);
        else if (name == "NODATA") g.base_slots_[i] = gs::expr::ExprValue(gs::core::kNoDataValue);
    }
    g.ready_ = true;
    return g;
}

double FuncGridder::evaluate_unchecked(double x, double y) const noexcept {
    std::vector<gs::expr::ExprValue> slots = base_slots_;
    if (x_slot_ >= 0) slots[static_cast<std::size_t>(x_slot_)] = gs::expr::ExprValue(x);
    if (y_slot_ >= 0) slots[static_cast<std::size_t>(y_slot_)] = gs::expr::ExprValue(y);

    gs::expr::EvalContext ctx;
    ctx.slots = slots;
    ctx.options.nodata_on_domain_error = cfg_.nodata_on_domain_error;

    auto r = gs::expr::eval(prog_, ctx);
    if (!r) return gs::core::kNoDataValue;
    if (!r->is_number()) return gs::core::kNoDataValue;
    const double v = r->as_number();
    if (!std::isfinite(v) || gs::core::is_nodata(v)) return gs::core::kNoDataValue;
    return v;
}

Result<double> FuncGridder::evaluate(double x, double y) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "FuncGridder is not initialised");
    }
    if (!std::isfinite(x) || !std::isfinite(y)) return gs::core::kNoDataValue;

    std::vector<gs::expr::ExprValue> slots = base_slots_;
    if (x_slot_ >= 0) slots[static_cast<std::size_t>(x_slot_)] = gs::expr::ExprValue(x);
    if (y_slot_ >= 0) slots[static_cast<std::size_t>(y_slot_)] = gs::expr::ExprValue(y);

    gs::expr::EvalContext ctx;
    ctx.slots = slots;
    ctx.options.nodata_on_domain_error = cfg_.nodata_on_domain_error;

    auto r = gs::expr::eval(prog_, ctx);
    if (!r) return r.error();
    if (!r->is_number()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Function expression did not yield a number",
                                    expression_);
    }
    const double v = r->as_number();
    if (!std::isfinite(v) || gs::core::is_nodata(v)) return gs::core::kNoDataValue;
    return v;
}

Result<std::vector<double>>
FuncGridder::evaluate_batch(std::span<const Point2D> points, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "FuncGridder is not initialised");
    }
    std::vector<double> out;
    out.resize(points.size());
    std::vector<gs::expr::ExprValue> slots = base_slots_;
    gs::expr::EvalContext ctx;
    ctx.options.nodata_on_domain_error = cfg_.nodata_on_domain_error;
    const std::size_t n = points.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (job != nullptr && (i & 255U) == 0 && job->is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "Grid from Function cancelled");
        }
        const Point2D p = points[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            out[i] = gs::core::kNoDataValue;
            continue;
        }
        if (x_slot_ >= 0) slots[static_cast<std::size_t>(x_slot_)] = gs::expr::ExprValue(p.x);
        if (y_slot_ >= 0) slots[static_cast<std::size_t>(y_slot_)] = gs::expr::ExprValue(p.y);
        ctx.slots = slots;
        auto r = gs::expr::eval(prog_, ctx);
        if (!r) return r.error();
        if (!r->is_number()) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "Grid from Function expression did not yield a number",
                                        expression_);
        }
        const double v = r->as_number();
        out[i] = (!std::isfinite(v) || gs::core::is_nodata(v)) ? gs::core::kNoDataValue : v;
    }
    if (job != nullptr) {
        if (job->is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "Grid from Function cancelled");
        }
        job->report_progress(1.0, "grid_from_function");
    }
    return out;
}

Result<Grid2D> FuncGridder::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "FuncGridder is not initialised");
    }
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Function: invalid grid geometry");
    }
    const auto n = geom.checked_node_count();
    if (!n.has_value()) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "Grid from Function: node count overflows");
    }
    if (*n == 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Function: empty grid geometry");
    }

    // Use compiled slot-bound parallel SIMD Grid Math evaluator (`gs::expr::eval_grid`).
    gs::expr::GridEvalOptions opts;
    opts.output_geom = geom;
    opts.nodata_on_domain_error = cfg_.nodata_on_domain_error;
    opts.job = job;
    if (job != nullptr && job->max_threads() > 0) {
        opts.max_threads = job->max_threads();
    }

    auto res = gs::expr::eval_grid(prog_, {}, opts);
    if (!res) return res.error();

    res->crs_wkt = cfg_.crs_wkt;
    if (job != nullptr && !job->is_cancelled()) {
        job->report_progress(1.0, "grid_from_function");
    }
    return res;
}

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
Result<double> eval_function_point(const FuncGridder& gridder, Point2D point) {
    return gridder.evaluate(point.x, point.y);
}

Result<Grid2D> grid_from_function(std::string_view expression, const GridGeometry& geom,
                                  JobContext* job) {
    FuncGridConfig cfg{};
    cfg.expression = std::string(expression);
    return grid_from_function(cfg, geom, job);
}

Result<Grid2D> grid_from_function(const FuncGridConfig& cfg, const GridGeometry& geom,
                                  JobContext* job) {
    auto g = FuncGridder::create(cfg);
    if (!g) return g.error();
    return g->grid(geom, job);
}

} // namespace gs::gridding
