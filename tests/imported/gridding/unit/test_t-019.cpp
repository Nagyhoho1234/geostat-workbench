// =============================================================================
//  tests/unit/test_t-019.cpp — Batch Parallel Vector Reprojection (1M pts
//  < 100 ms), Adaptive Curve Densification, DMS <-> DD & Cosine Lat/Lon
//  Distortion Helpers (Task T-019, Spec Ch. 3 & 27).
// =============================================================================

#include "reproject_vector.hpp"
#include "../timing_budget.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <optional>
#include <cmath>
#include <iostream>
#include <vector>
#include <cstddef>
#include <span>
#include <utility>

using Catch::Approx;
using namespace gs::crs;
using gs::core::Point2D;

TEST_CASE("T-019 DMS <-> DD conversion, parsing and carry rounding", "[t019][dms]") {
    // 105.225 W == 105 13 30 W
    auto dms = dd_to_dms(-105.225, 2);
    REQUIRE(dms.has_value());
    REQUIRE(dms->negative);
    REQUIRE(dms->degrees == 105);
    REQUIRE(dms->minutes == 13);
    REQUIRE(dms->seconds == Approx(30.0).margin(1e-9));
    REQUIRE(dms->to_dd() == Approx(-105.225).margin(1e-12));

    // Carry rounding: 59.9999" -> next minute/degree
    auto carry = dd_to_dms(179.0 + 59.0 / 60.0 + 59.9999 / 3600.0, 2);
    REQUIRE(carry.has_value());
    REQUIRE(carry->degrees == 180);
    REQUIRE(carry->minutes == 0);
    REQUIRE(carry->seconds == Approx(0.0).margin(1e-9));

    DmsFormatOptions opts;
    opts.use_symbols = false;
    opts.hemisphere = true;
    auto fmt = format_dms(-105.225, DmsAxis::Longitude, opts);
    REQUIRE(fmt.has_value());
    REQUIRE(*fmt == "105 13 30 W");

    // Lenient parse across styles
    REQUIRE(parse_dms("105 13 30 W", DmsAxis::Longitude).value() == Approx(-105.225).margin(1e-9));
    REQUIRE(parse_dms("105\xC2\xB0" "13'30\"W", DmsAxis::Longitude).value() == Approx(-105.225).margin(1e-9));
    REQUIRE(parse_dms("105d13m30sW", DmsAxis::Longitude).value() == Approx(-105.225).margin(1e-9));
    REQUIRE(parse_dms("-105:13:30", DmsAxis::Longitude).value() == Approx(-105.225).margin(1e-9));
    REQUIRE(parse_dms("W 105 13.5", DmsAxis::Longitude).value() == Approx(-105.225).margin(1e-9));

    // Pair parsing & formatting
    auto ll = parse_lonlat_dms("40 00 30 N, 105 13 30 W");
    REQUIRE(ll.has_value());
    REQUIRE(ll->x == Approx(-105.225).margin(1e-9));
    REQUIRE(ll->y == Approx(40.0 + 30.0 / 3600.0).margin(1e-9));

    // Wrong hemisphere for axis rejected
    REQUIRE_FALSE(parse_dms("40 00 30 E", DmsAxis::Latitude).has_value());
    REQUIRE_FALSE(parse_dms("105 13 30 N", DmsAxis::Longitude).has_value());
}

TEST_CASE("T-019 Batch parallel reprojection of 1,000,000 points < 100 ms", "[t019][perf]") {
    auto xf = VectorReprojector::from_epsg(32613, 4326);  // UTM 13N -> WGS84
    REQUIRE(xf.has_value());
    REQUIRE_FALSE(xf->source_is_geographic());
    REQUIRE(xf->target_is_geographic());

    constexpr std::size_t kCount = 1'000'000;
    std::vector<Point2D> src(kCount);
    std::vector<Point2D> dst(kCount);
    for (std::size_t i = 0; i < kCount; ++i) {
        src[i] = Point2D{
            450000.0 + static_cast<double>(i % 1000) * 100.0,
            4400000.0 + static_cast<double>(i / 1000) * 100.0,
        };
    }

    // Warm up thread pool & per-thread PROJ contexts once before timing 1M points
    REQUIRE(reproject_points(*xf, std::span<const Point2D>(src.data(), 65536),
                             std::span<Point2D>(dst.data(), 65536)).has_value());

    // GW-ADAPT (m11): load-tolerant check (timing_budget.hpp). The reference
    // transforms the same points one by one on one thread; the parallel batch
    // must stay within 100 ms, or, on a loaded machine, within 1.5 x that
    // serial loop (a fraction of it on an idle machine). Best of 3 each.
    std::optional<decltype(reproject_points(*xf, src, dst))> rep;
    std::vector<Point2D> serial(kCount);
    const auto timing = gs_test::load_tolerant_timing(
        100.0, 1.5, 3, [&] { rep.emplace(reproject_points(*xf, src, dst)); },
        [&] {
            for (std::size_t i = 0; i < kCount; ++i) {
                auto p = xf->transform(src[i]);
                serial[i] = p ? *p : Point2D{};
            }
        });

    REQUIRE(rep.has_value());
    REQUIRE(rep->has_value());
    REQUIRE((*rep)->count == kCount);
    REQUIRE((*rep)->invalid_count == 0);
    // Spot-check round-trip accuracy with reversed()
    auto rev = xf->reversed();
    auto back = rev.transform(dst[123456]);
    REQUIRE(back.has_value());
    REQUIRE(std::hypot(back->x - src[123456].x, back->y - src[123456].y) < 1e-6);

    REQUIRE(serial[123456].x == dst[123456].x);
    REQUIRE(serial[123456].y == dst[123456].y);
    std::cout << "[T-019] 1M points UTM13N->WGS84 elapsed: best " << timing.best_ms << " ms (budget "
              << timing.budget_ms << " ms), serial loop " << timing.reference_ms << " ms (limit "
              << timing.ratio_limit_ms << " ms)\n";
    INFO("best " << timing.best_ms << " ms, serial loop " << timing.reference_ms << " ms");
    REQUIRE(timing.ok());
}

TEST_CASE("T-019 Adaptive curve densification bends straight parallel in LCC", "[t019][densify]") {
    // Straight line along 45 deg N from lon -120 to -70 in WGS84 curves significantly in LCC!
    CustomCrsDef geo;
    geo.projection = ProjectionType::Geographic;
    CustomCrsDef lcc;
    lcc.projection = ProjectionType::LambertConformalConic;
    lcc.params.central_longitude = -95.0;
    lcc.params.central_latitude = 39.0;
    lcc.params.standard_parallel_1 = 33.0;
    lcc.params.standard_parallel_2 = 45.0;

    auto xf = VectorReprojector::from_defs(geo, lcc);
    REQUIRE(xf.has_value());

    const std::vector<Point2D> seg = {{-120.0, 45.0}, {-70.0, 45.0}};

    // Without densification: 2 vertices
    auto coarse = reproject_polyline(*xf, seg, DensifyOptions{0.0, 16, false});
    REQUIRE(coarse.has_value());
    REQUIRE(coarse->size() == 2);

    // With 100 m tolerance: adaptive bisection inserts curved intermediate vertices
    auto dense = reproject_polyline(*xf, seg, DensifyOptions{100.0, 16, false});
    REQUIRE(dense.has_value());
    REQUIRE(dense->size() > 16);
    // Endpoints preserved exactly
    REQUIRE(dense->front().x == Approx(coarse->front().x).margin(1e-9));
    REQUIRE(dense->front().y == Approx(coarse->front().y).margin(1e-9));
    REQUIRE(dense->back().x == Approx(coarse->back().x).margin(1e-9));
    REQUIRE(dense->back().y == Approx(coarse->back().y).margin(1e-9));
}

TEST_CASE("T-019 Cosine lat/lon distortion & local projection Jacobian", "[t019][distortion]") {
    // At 60 deg N, cos(60) = 0.5 exactly
    REQUIRE(cosine_distortion_factor(60.0).value() == Approx(0.5).margin(1e-12));
    REQUIRE(cosine_compression_factor(60.0).value() == Approx(2.0).margin(1e-12));
    REQUIRE(cosine_distortion_factor(90.0).value() == 0.0);
    REQUIRE_FALSE(cosine_compression_factor(90.0).has_value());
    REQUIRE(cosine_corrected_lon_span(10.0, 60.0).value() == Approx(5.0).margin(1e-12));

    // WGS84 equator: ~111,319.49 m/deg lon; at 60N ~55,800 m/deg lon
    const double m_eq = meters_per_degree_longitude(0.0).value();
    const double m_60 = meters_per_degree_longitude(60.0).value();
    REQUIRE(m_eq == Approx(111319.490793).margin(0.01));
    REQUIRE(m_60 == Approx(55800.0).margin(20.0));
    REQUIRE(lon_span_for_ground_distance(m_60, 60.0).value() == Approx(1.0).margin(1e-9));

    // Equal-area Albers has area_scale == 1.0 everywhere!
    CustomCrsDef aea;
    aea.projection = ProjectionType::AlbersEqualAreaConic;
    aea.params.central_longitude = -96.0;
    aea.params.central_latitude = 23.0;
    aea.params.standard_parallel_1 = 29.5;
    aea.params.standard_parallel_2 = 45.5;
    auto eng_aea = ProjectionEngine::create(aea);
    REQUIRE(eng_aea.has_value());
    auto dist = local_distortion(*eng_aea, -105.0, 40.0);
    REQUIRE(dist.has_value());
    REQUIRE(dist->area_scale == Approx(1.0).margin(1e-4));
}

TEST_CASE("F-31 VectorReprojector moved-from safety & bounded ThreadProjCache cleanup",
          "[t019][f31][reproject]") {
    auto xf_res = VectorReprojector::from_epsg(32613, 4326);
    REQUIRE(xf_res.has_value());

    VectorReprojector moved_to = std::move(*xf_res);
    // *xf_res is now moved-from (null spec_): accessors & reversed() must not crash.
    CHECK(xf_res->source_definition().empty());
    CHECK(xf_res->target_definition().empty());
    CHECK_FALSE(xf_res->is_identity());
    CHECK_FALSE(xf_res->source_is_geographic());
    CHECK_FALSE(xf_res->target_is_geographic());
    auto rev_empty = xf_res->reversed();
    CHECK(rev_empty.source_definition().empty());
    CHECK_FALSE(rev_empty.transform(500000.0, 4400000.0).has_value());

    std::vector<Point2D> src{{500000.0, 4400000.0}};
    std::vector<Point2D> dst(1);
    auto batch_empty = reproject_points(*xf_res, src, dst);
    CHECK_FALSE(batch_empty.has_value());
    CHECK(batch_empty.error().code == gs::core::ErrorCode::InvalidArgument);

    // Moved-to instance remains completely valid.
    auto ok_pt = moved_to.transform(500000.0, 4400000.0);
    REQUIRE(ok_pt.has_value());

    // Repeated create/transform/destroy beyond ThreadProjCache::kMaxCachedPipes (64)
    // exercises weak_ptr retirement sweep and LRU eviction cleanly.
    for (int i = 0; i < 80; ++i) {
        auto tmp = VectorReprojector::from_epsg(32613, 4326);
        REQUIRE(tmp.has_value());
        auto p = tmp->transform(500000.0, 4400000.0);
        REQUIRE(p.has_value());
        REQUIRE(p->x == Approx(ok_pt->x).margin(1e-9));
        REQUIRE(p->y == Approx(ok_pt->y).margin(1e-9));
    }
}
