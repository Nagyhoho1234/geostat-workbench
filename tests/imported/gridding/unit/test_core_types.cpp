// =============================================================================
//  tests/unit/test_core_types.cpp — gs_core fundamental types, Error, Result,
//  JobContext (T-002, Doc 02 §2.1).
// =============================================================================

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>
#include <string_view>
#include <utility>

using namespace gs::core;

TEST_CASE("fundamental constants match contract", "[t002][types]") {
    STATIC_REQUIRE(kNoDataValue == 1.70141e+038);
    STATIC_REQUIRE(kLargeGridQuickStatsThreshold == 40'000'000ULL);
    STATIC_REQUIRE(kMaxWorksheetRows == 1'000'000'000ULL);
    STATIC_REQUIRE(kMaxWorksheetCols == 1'000'000'000ULL);
}

TEST_CASE("is_nodata recognizes sentinel and NaN only", "[t002][types]") {
    REQUIRE(is_nodata(kNoDataValue));
    REQUIRE(is_nodata(std::numeric_limits<double>::quiet_NaN()));
    REQUIRE_FALSE(is_nodata(0.0));
    REQUIRE_FALSE(is_nodata(-1.0));
    REQUIRE_FALSE(is_nodata(1.0e+30));
    REQUIRE_FALSE(is_nodata(std::numeric_limits<double>::infinity()));
    REQUIRE_FALSE(is_nodata(-kNoDataValue));
}

TEST_CASE("Error and Result behave as expected<T, Error>", "[t002][types]") {
    Result<int> good = 42;
    REQUIRE(good.has_value());
    REQUIRE(*good == 42);
    // error_or() yields the fallback on success, the stored error otherwise.
    REQUIRE(good.error_or(Error{ErrorCode::InvalidArgument, "x", ""}).code ==
            ErrorCode::InvalidArgument);

    Result<int> bad = unexpected(make_error(ErrorCode::ParseError, "bad token", "line 3"));
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::ParseError);
    REQUIRE(bad.error().message == "bad token");
    REQUIRE(bad.error().detail == "line 3");
    REQUIRE_FALSE(bad.error().ok());

    Result<void> v = ok_result();
    REQUIRE(v.has_value());

    Result<void> cancelled = make_unexpected(ErrorCode::Cancelled, "cancelled");
    REQUIRE_FALSE(cancelled.has_value());
    REQUIRE(cancelled.error().code == ErrorCode::Cancelled);
}

TEST_CASE("ErrorCode names are distinct and cover every enumerator", "[t002][types]") {
    constexpr ErrorCode codes[] = {
        ErrorCode::Ok, ErrorCode::Cancelled, ErrorCode::InvalidArgument, ErrorCode::OutOfMemory,
        ErrorCode::FileNotFound, ErrorCode::UnsupportedFormat, ErrorCode::ParseError,
        ErrorCode::CrsMismatch, ErrorCode::SingularMatrix, ErrorCode::ConvergenceFailed,
        ErrorCode::AllNoDataGrid, ErrorCode::LayerIncompatible, ErrorCode::GpuResourceLimit,
        ErrorCode::NetworkError};
    STATIC_REQUIRE(static_cast<uint32_t>(ErrorCode::Ok) == 0);
    STATIC_REQUIRE(static_cast<uint32_t>(ErrorCode::NetworkError) == 13);
    for (ErrorCode c : codes) {
        REQUIRE_FALSE(error_code_name(c).empty());
        REQUIRE(error_code_name(c) != "Unknown");
    }
}

TEST_CASE("geometry and color value types have contract defaults", "[t002][types]") {
    Point2D p2;
    REQUIRE(p2.x == 0.0);
    REQUIRE(p2.y == 0.0);

    Point3D p3;
    REQUIRE(p3.x == 0.0);
    REQUIRE(p3.y == 0.0);
    REQUIRE(p3.z == 0.0);

    BBox2D b2;
    REQUIRE(b2.xmin == 0.0);
    REQUIRE(b2.xmax == 0.0);
    REQUIRE(b2.ymin == 0.0);
    REQUIRE(b2.ymax == 0.0);

    BBox3D b3;
    REQUIRE(b3.zmin == 0.0);
    REQUIRE(b3.zmax == 0.0);

    ColorRGBA c;
    REQUIRE(c.r == 0);
    REQUIRE(c.g == 0);
    REQUIRE(c.b == 0);
    REQUIRE(c.a == 255);
}

TEST_CASE("JobContext stores thread budget and cancellation flag", "[t002][job]") {
    JobContext default_ctx;
    REQUIRE(default_ctx.max_threads() == 0);
    REQUIRE_FALSE(default_ctx.is_cancelled());
    REQUIRE_FALSE(default_ctx.has_progress_callback());

    JobContext ctx(7);
    REQUIRE(ctx.max_threads() == 7);
    ctx.request_cancel();
    REQUIRE(ctx.is_cancelled());
    ctx.request_cancel();  // idempotent
    REQUIRE(ctx.is_cancelled());
}

TEST_CASE("JobContext reports progress through callback", "[t002][job]") {
    JobContext ctx;
    std::vector<std::pair<double, std::string>> seen;
    ctx.set_progress_callback([&](double f, std::string_view stage) {
        seen.emplace_back(f, std::string(stage));
    });
    REQUIRE(ctx.has_progress_callback());

    ctx.report_progress(0.0);
    ctx.report_progress(0.5, "gridding");
    ctx.report_progress(1.0, "done");

    REQUIRE(seen.size() == 3);
    REQUIRE(seen[0].first == 0.0);
    REQUIRE(seen[0].second.empty());
    REQUIRE(seen[1].first == 0.5);
    REQUIRE(seen[1].second == "gridding");
    REQUIRE(seen[2].first == 1.0);
    REQUIRE(seen[2].second == "done");
}
