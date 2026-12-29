// =============================================================================
//  tests/unit/test_t-011.cpp — Vectorized eval_grid (<200ms on 10M cells) &
//  Worksheet Interval Stats (reverse range Z..A & NoData rules) (Task T-011).
// =============================================================================

#include "grid_eval.hpp"
#include "../timing_budget.hpp"
#include "interval_stats.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <iostream>
#include <vector>
#include <cstddef>
#include <string>
#include <string_view>
#include <optional>
#include <thread>

using Catch::Approx;
using namespace gs::expr;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::kNoDataValue;

namespace {

Grid2D make_grid(uint64_t rows, uint64_t cols, double val) {
    Grid2D g;
    g.geom = GridGeometry{rows, cols, 0.0, static_cast<double>(cols - 1),
                          0.0, static_cast<double>(rows - 1)};
    g.z.assign(static_cast<std::size_t>(rows * cols), val);
    g.recompute_extents();
    return g;
}

}  // namespace

TEST_CASE("T-011 eval_grid evaluates X/Y/multi-grid expressions and NoData policies",
          "[t011][grid_eval]") {
    Grid2D a = make_grid(4, 5, 2.0);
    Grid2D b = make_grid(4, 5, 3.0);
    a.at(1, 2) = kNoDataValue;  // inject NoData cell

    const GridBinding binds[] = {{"A", &a}, {"B", &b}};

    // KeepNoData (default): arithmetic propagates NoData
    auto r1 = eval_grid("A * 10 + B + X - Y", binds);
    REQUIRE(r1.has_value());
    REQUIRE(r1->geom.rows == 4);
    REQUIRE(r1->geom.cols == 5);
    REQUIRE(r1->nodata_count == 1);
    REQUIRE(gs::core::is_nodata(r1->at(1, 2)));
    // At (r=2, c=3): x=3, y=2 => 2*10 + 3 + 3 - 2 = 24
    REQUIRE(r1->at(2, 3) == Approx(24.0).epsilon(1e-12));

    // Explicit IF(isnodata(A), ...) replaces NoData cleanly
    auto r2 = eval_grid("IF(isnodata(A), -999, A + B)", binds);
    REQUIRE(r2.has_value());
    REQUIRE(r2->nodata_count == 0);
    REQUIRE(r2->at(1, 2) == Approx(-999.0));
    REQUIRE(r2->at(0, 0) == Approx(5.0));

    // RemapToValue replaces input NoData before evaluating
    GridEvalOptions remap_opts;
    remap_opts.nodata_policy = GridNoDataPolicy::RemapToValue;
    remap_opts.nodata_remap_value = 0.0;
    auto r3 = eval_grid("A + B", binds, remap_opts);
    REQUIRE(r3.has_value());
    REQUIRE(r3->nodata_count == 0);
    REQUIRE(r3->at(1, 2) == Approx(3.0));
    REQUIRE(r3->at(0, 0) == Approx(5.0));

    // Pure coordinate expression (no input grids) using explicit output_geom
    GridEvalOptions geom_opts;
    geom_opts.output_geom = GridGeometry{3, 3, -1.0, 1.0, -1.0, 1.0};
    auto r4 = eval_grid("X*X + Y*Y", {}, geom_opts);
    REQUIRE(r4.has_value());
    REQUIRE(r4->at(1, 1) == Approx(0.0).margin(1e-12));
    REQUIRE(r4->at(0, 0) == Approx(2.0).epsilon(1e-12));
    REQUIRE(r4->zmin == Approx(0.0).margin(1e-12));
    REQUIRE(r4->zmax == Approx(2.0).epsilon(1e-12));
}

TEST_CASE("T-011 10M-cell Grid Math performance benchmark (< 200 ms)", "[t011][perf]") {
    // 2500 x 4000 = 10,000,000 cells
    constexpr uint64_t kRows = 2500;
    constexpr uint64_t kCols = 4000;
    Grid2D a = make_grid(kRows, kCols, 3.0);
    Grid2D b = make_grid(kRows, kCols, 4.0);
    const GridBinding binds[] = {{"A", &a}, {"B", &b}};

    auto prog = compile("sqrt(A * A + B * B) + 0.5 * X - 0.25 * Y");
    REQUIRE(prog.has_value());

    // GW-ADAPT (m11): load-tolerant check (timing_budget.hpp). The reference
    // is the same formula as a plain C++ loop on as many threads as eval_grid
    // uses; eval_grid must stay within 200 ms, or, on a loaded machine, within
    // 15 x the reference (an idle 16-thread machine: 36 ms against 5.9 ms, a
    // ratio of about 6). Best of 5 interleaved runs each.
    std::optional<gs::core::Result<Grid2D>> res;
    std::vector<double> ref(static_cast<std::size_t>(kRows * kCols));
    const unsigned nthreads = std::max(1u, std::thread::hardware_concurrency());
    const auto timing = gs_test::load_tolerant_timing(
        200.0, 15.0, 5, [&] { res.emplace(eval_grid(*prog, binds)); },
        [&] {
            std::vector<std::thread> pool;
            for (unsigned t = 0; t < nthreads; ++t)
                pool.emplace_back([&, t] {
                    for (uint64_t r = t; r < kRows; r += nthreads) {
                        const double y = a.geom.y_at(r);
                        for (uint64_t c = 0; c < kCols; ++c) {
                            const std::size_t k = static_cast<std::size_t>(r * kCols + c);
                            ref[k] = std::sqrt(a.z[k] * a.z[k] + b.z[k] * b.z[k]) + 0.5 * a.geom.x_at(c) - 0.25 * y;
                        }
                    }
                });
            for (auto& th : pool) th.join();
        });

    REQUIRE(res.has_value());
    REQUIRE(res->has_value());
    const Grid2D& out = **res;
    REQUIRE(out.z.size() == 10'000'000ULL);
    REQUIRE(out.nodata_count == 0);
    // Spot check (0,0) => sqrt(9+16) = 5.0; (100, 200) => 5 + 100 - 25 = 80.0
    REQUIRE(out.at(0, 0) == Approx(5.0).epsilon(1e-12));
    REQUIRE(out.at(100, 200) == Approx(80.0).epsilon(1e-12));
    REQUIRE(out.at(100, 200) == Approx(ref[100 * kCols + 200]).epsilon(1e-12));
    std::cout << "[T-011] 10M-cell Grid Math elapsed: best " << timing.best_ms << " ms (budget " << timing.budget_ms
              << " ms), plain loop " << timing.reference_ms << " ms (limit " << timing.ratio_limit_ms << " ms)\n";
    INFO("best " << timing.best_ms << " ms, plain loop " << timing.reference_ms << " ms");
    REQUIRE(timing.ok());
}

TEST_CASE("T-011 Worksheet interval stats: forward, reverse Z..A, row ranges & NoData",
          "[t011][interval_stats]") {
    // Column label roundtrip
    REQUIRE(parse_column_label("A").value() == 0);
    REQUIRE(parse_column_label("Z").value() == 25);
    REQUIRE(parse_column_label("AA").value() == 26);
    REQUIRE(format_column_label(0) == "A");
    REQUIRE(format_column_label(25) == "Z");
    REQUIRE(format_column_label(26) == "AA");

    // 4 rows x 26 columns (A..Z)
    DenseWorksheetView sheet;
    sheet.rows = 4;
    sheet.cols = 26;
    sheet.cells.assign(4 * 26, ExprValue(kNoDataValue));

    // Row 0: A=10, B=20, C=NoData, D="text", E=40, ..., Z=100
    sheet.cells[0 * 26 + 0] = 10.0;                  // A
    sheet.cells[0 * 26 + 1] = 20.0;                  // B
    sheet.cells[0 * 26 + 2] = kNoDataValue;          // C (blank/NoData)
    sheet.cells[0 * 26 + 3] = ExprValue(std::string("ignore"));   // D (text skipped)
    sheet.cells[0 * 26 + 4] = 40.0;                  // E
    sheet.cells[0 * 26 + 25] = 100.0;                // Z

    // Forward range A..Z skips NoData and text! Valid = {10, 20, 40, 100}
    auto eval0 = [&](std::string_view expr) -> double {
        auto r = eval_worksheet_expr(expr, sheet, 0, 0);
        REQUIRE(r.has_value());
        REQUIRE(r->is_number());
        return r->as_number();
    };

    REQUIRE(eval0("count(A..Z)") == 4.0);
    REQUIRE(eval0("sum(A..Z)") == Approx(170.0));
    REQUIRE(eval0("avg(A..Z)") == Approx(42.5));
    REQUIRE(eval0("rowmin(A..Z)") == Approx(10.0));
    REQUIRE(eval0("rowmax(A..Z)") == Approx(100.0));
    REQUIRE(eval0("median(A..Z)") == Approx(30.0));
    REQUIRE(eval0("first(A..Z)") == Approx(10.0));
    REQUIRE(eval0("last(A..Z)") == Approx(100.0));

    // Sample std dev of {10, 20, 40, 100}: mean=42.5, sq diff = 1056.25+506.25+6.25+3306.25 = 4875
    // sample var = 4875 / 3 = 1625, std = sqrt(1625)
    REQUIRE(eval0("std(A..Z)") == Approx(std::sqrt(1625.0)).epsilon(1e-12));

    // Reverse range Z..A: symmetric stats match forward, first/last swap!
    REQUIRE(eval0("count(Z..A)") == 4.0);
    REQUIRE(eval0("sum(Z..A)") == Approx(170.0));
    REQUIRE(eval0("avg(Z..A)") == Approx(42.5));
    REQUIRE(eval0("rowmin(Z..A)") == Approx(10.0));
    REQUIRE(eval0("rowmax(Z..A)") == Approx(100.0));
    REQUIRE(eval0("std(Z..A)") == Approx(std::sqrt(1625.0)).epsilon(1e-12));
    REQUIRE(eval0("first(Z..A)") == Approx(100.0));
    REQUIRE(eval0("last(Z..A)") == Approx(10.0));

    // All-NoData row (Row 2): count == 0, sum/avg/std/rowmin/rowmax == kNoDataValue
    auto eval2 = [&](std::string_view expr) -> double {
        auto r = eval_worksheet_expr(expr, sheet, 2, 0);
        REQUIRE(r.has_value());
        return r->as_number();
    };
    REQUIRE(eval2("count(A..Z)") == 0.0);
    REQUIRE(gs::core::is_nodata(eval2("sum(A..Z)")));
    REQUIRE(gs::core::is_nodata(eval2("avg(A..Z)")));
    REQUIRE(gs::core::is_nodata(eval2("std(A..Z)")));
    REQUIRE(gs::core::is_nodata(eval2("rowmin(A..Z)")));
    REQUIRE(gs::core::is_nodata(eval2("rowmax(A..Z)")));

    // Single valid cell in row 3 -> std returns NoData (needs >= 2), avg/sum return value
    sheet.cells[3 * 26 + 1] = 7.5;
    auto r_single_std = eval_worksheet_expr("std(A..Z)", sheet, 3, 0);
    REQUIRE(r_single_std.has_value());
    REQUIRE(gs::core::is_nodata(r_single_std->as_number()));
    auto r_single_avg = eval_worksheet_expr("avg(A..Z)", sheet, 3, 0);
    REQUIRE(r_single_avg.has_value());
    REQUIRE(r_single_avg->as_number() == Approx(7.5));

    // Column/row range _1.._4 and reverse _4.._1 along column B (col=1): values {20, ND, ND, 7.5}
    auto eval_colB = [&](std::string_view expr) -> double {
        auto r = eval_worksheet_expr(expr, sheet, 0, 1);
        REQUIRE(r.has_value());
        return r->as_number();
    };
    REQUIRE(eval_colB("sum(_1.._4)") == Approx(27.5));
    REQUIRE(eval_colB("sum(_4.._1)") == Approx(27.5));
    REQUIRE(eval_colB("first(_1.._4)") == Approx(20.0));
    REQUIRE(eval_colB("first(_4.._1)") == Approx(7.5));
    // Composed expression with cell ref + interval stat
    REQUIRE(eval_colB("A1 + sum(E..A)") == Approx(10.0 + 70.0));
}

TEST_CASE("T-011 eval_grid bitwise/shift with NoData, Xor NoData, overflow sanitize, and domain errors",
          "[t011][grid_eval][f02]") {
    // 1. Bitwise & shift operations in a tile that contains 1 NoData cell must
    //    preserve all valid cells instead of wiping the tile to kNoDataValue.
    {
        Grid2D a = make_grid(4, 5, 6.0);
        Grid2D b = make_grid(4, 5, 3.0);
        a.at(1, 2) = kNoDataValue;
        const GridBinding binds[] = {{"A", &a}, {"B", &b}};

        auto r_and = eval_grid("A & B", binds);
        REQUIRE(r_and.has_value());
        REQUIRE(r_and->nodata_count == 1);
        REQUIRE(gs::core::is_nodata(r_and->at(1, 2)));
        REQUIRE(r_and->at(0, 0) == Approx(2.0));
        REQUIRE(r_and->at(3, 4) == Approx(2.0));

        auto r_or = eval_grid("A | B", binds);
        REQUIRE(r_or.has_value());
        REQUIRE(r_or->nodata_count == 1);
        REQUIRE(gs::core::is_nodata(r_or->at(1, 2)));
        REQUIRE(r_or->at(0, 0) == Approx(7.0));

        auto r_shl = eval_grid("A << B", binds);
        REQUIRE(r_shl.has_value());
        REQUIRE(r_shl->nodata_count == 1);
        REQUIRE(gs::core::is_nodata(r_shl->at(1, 2)));
        REQUIRE(r_shl->at(0, 0) == Approx(48.0));

        auto r_shr = eval_grid("A >> 1", binds);
        REQUIRE(r_shr.has_value());
        REQUIRE(r_shr->nodata_count == 1);
        REQUIRE(gs::core::is_nodata(r_shr->at(1, 2)));
        REQUIRE(r_shr->at(0, 0) == Approx(3.0));

        // Out-of-range shift counts match vm.cpp safely.
        auto r_shl_oob = eval_grid("A << 70", binds);
        REQUIRE(r_shl_oob.has_value());
        REQUIRE(r_shl_oob->nodata_count == 1);
        REQUIRE(r_shl_oob->at(0, 0) == Approx(0.0));

        Grid2D neg = make_grid(2, 2, -8.0);
        neg.at(0, 1) = kNoDataValue;
        const GridBinding neg_binds[] = {{"A", &neg}};
        auto r_shr_oob = eval_grid("A >> 70", neg_binds);
        REQUIRE(r_shr_oob.has_value());
        REQUIRE(r_shr_oob->nodata_count == 1);
        REQUIRE(r_shr_oob->at(0, 0) == Approx(-1.0));
    }

    // 2. Xor NoData handling matches vm.cpp (NoData is falsy, not propagating NoData).
    {
        Grid2D a = make_grid(1, 4, 0.0);
        Grid2D b = make_grid(1, 4, 0.0);
        a.z = {0.0, 1.0, kNoDataValue, kNoDataValue};
        b.z = {kNoDataValue, kNoDataValue, 1.0, 0.0};
        const GridBinding binds[] = {{"A", &a}, {"B", &b}};

        auto r_tile = eval_grid("A XOR B", binds);
        REQUIRE(r_tile.has_value());
        REQUIRE(r_tile->nodata_count == 0);
        REQUIRE(r_tile->at(0, 0) == Approx(0.0));
        REQUIRE(r_tile->at(0, 1) == Approx(1.0));
        REQUIRE(r_tile->at(0, 2) == Approx(1.0));
        REQUIRE(r_tile->at(0, 3) == Approx(0.0));

        auto r_cell = eval_grid("IF(1, A XOR B, 0)", binds);
        REQUIRE(r_cell.has_value());
        REQUIRE(r_cell->nodata_count == 0);
        for (uint64_t c = 0; c < 4; ++c) {
            REQUIRE(r_cell->at(0, c) == Approx(r_tile->at(0, c)));
        }
    }

    // 3. Overflow on !any_nd Add/Subtract/Multiply is sanitized to kNoDataValue (no +-inf leak).
    {
        Grid2D big = make_grid(2, 2, 1e308);
        const GridBinding binds[] = {{"A", &big}};

        for (std::string_view expr : {"A + A", "(-A) - A", "A * 2.0"}) {
            auto r = eval_grid(expr, binds);
            REQUIRE(r.has_value());
            REQUIRE(r->nodata_count == 4);
            for (double v : r->z) {
                REQUIRE(gs::core::is_nodata(v));
                REQUIRE_FALSE(std::isinf(v));
            }
        }
    }

    // 4. opts.nodata_on_domain_error == false propagates domain errors on both
    //    straight-line and branching numeric expressions.
    {
        Grid2D a = make_grid(2, 2, 4.0);
        a.at(1, 1) = 0.0;
        const GridBinding binds[] = {{"A", &a}};

        GridEvalOptions strict;
        strict.nodata_on_domain_error = false;

        auto r_div = eval_grid("1 / A", binds, strict);
        REQUIRE_FALSE(r_div.has_value());

        a.at(1, 1) = -4.0;
        auto r_sqrt = eval_grid("sqrt(A)", binds, strict);
        REQUIRE_FALSE(r_sqrt.has_value());

        auto r_branch_err = eval_grid("IF(A < 0, sqrt(A), A)", binds, strict);
        REQUIRE_FALSE(r_branch_err.has_value());

        // Guarded branch short-circuits away from the domain error and succeeds.
        auto r_branch_ok = eval_grid("IF(A >= 0, sqrt(A), -1)", binds, strict);
        REQUIRE(r_branch_ok.has_value());
        REQUIRE(r_branch_ok->at(0, 0) == Approx(2.0));
        REQUIRE(r_branch_ok->at(1, 1) == Approx(-1.0));
    }
}
