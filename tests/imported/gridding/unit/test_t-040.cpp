// =============================================================================
//  tests/unit/test_t-040.cpp — Inverse Distance to a Power (IDW)
//
//  Task T-040, Wave 2 / WS-04, Spec Ch. 4, Doc 03 §3.1 and §1.
//  Verification gate:
//    * exact when sigma == 0 (G-01);
//    * fault barrier and anisotropy verified;
//    * breaklines supersede Z, power / smoothing / neighbourhood semantics.
// =============================================================================

#include "../../libs/gs_gridding/src/grid_idw.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <random>
#include <vector>
#include <cstdint>
#include <string_view>
#include <utility>

using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::is_nodata;
using gs::core::JobContext;
using gs::core::kNoDataValue;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

// -------- Independent brute-force reference (plain formulas, no shared code) --
struct RefSample {
    double x, y, z;
};

double ref_lag(RefSample a, RefSample b, double ratio, double angle_deg) {
    const double theta = angle_deg * kPi / 180.0;
    const double ct = std::cos(theta);
    const double st = std::sin(theta);
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double u = ct * dx + st * dy;
    const double v = -ratio * st * dx + ratio * ct * dy;
    return std::sqrt(u * u + v * v);
}

double ref_idw(const std::vector<RefSample>& s, double qx, double qy,
               double power, double smooth, double ratio, double angle_deg) {
    double sw = 0.0, swz = 0.0;
    for (const RefSample& p : s) {
        const double h = ref_lag(RefSample{qx, qy, 0.0}, p, ratio, angle_deg);
        if (smooth == 0.0 && h == 0.0) return p.z;
        const double d = std::sqrt(h * h + smooth * smooth);
        const double w = 1.0 / std::pow(d, power);
        sw += w;
        swz += w * p.z;
    }
    return swz / sw;
}

std::vector<PipelinePoint> to_points(const std::vector<RefSample>& s) {
    std::vector<PipelinePoint> out;
    out.reserve(s.size());
    for (const RefSample& p : s) out.push_back(PipelinePoint{p.x, p.y, p.z});
    return out;
}

const std::vector<RefSample>& demo_samples() {
    static const std::vector<RefSample> s = {
        {0.0, 0.0, 1.0},   {2.0, 0.0, 4.0},  {0.0, 3.0, -2.0},
        {5.0, 2.0, 7.5},   {-1.5, 2.5, 0.0}, {3.0, -2.0, 3.25},
        {1.0, 5.0, 9.0},   {4.0, 4.0, -6.0},
    };
    return s;
}

} // namespace

// =============================================================================
//  Configuration validation
// =============================================================================
TEST_CASE("T-040 IdwConfig validation rejects illegal values") {
    IdwConfig cfg;
    REQUIRE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.power = 0.0;
    auto r = validate_idw_config(cfg);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    cfg.power = -1.0;
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    cfg.power = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_FALSE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.power = std::numeric_limits<double>::infinity();
    REQUIRE_FALSE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.smooth = -0.001;
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    cfg.smooth = std::numeric_limits<double>::infinity();
    REQUIRE_FALSE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.anisotropy.ratio = 0.99;
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    cfg.anisotropy.ratio = 1.0;
    REQUIRE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.anisotropy.angle_degrees = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_FALSE(validate_idw_config(cfg).has_value());

    cfg = IdwConfig{};
    cfg.search_radius = -1.0;
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    cfg.breakline_tolerance = -0.5;
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);

    cfg = IdwConfig{};
    ConstraintLine bad;
    bad.vertices = {gs::core::Point2D{0.0, 0.0},
                    gs::core::Point2D{std::numeric_limits<double>::infinity(), 1.0}};
    cfg.constraints.push_back(bad);
    REQUIRE(validate_idw_config(cfg).error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-040 sample preparation rejects empty and non-finite input") {
    IdwConfig cfg;
    std::vector<PipelinePoint> empty;
    REQUIRE_FALSE(idw_prepare_samples(empty, cfg).has_value());

    std::vector<PipelinePoint> garbage = {
        PipelinePoint{std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0},
        PipelinePoint{0.0, std::numeric_limits<double>::infinity(), 1.0},
        PipelinePoint{0.0, 0.0, kNoDataValue},
        PipelinePoint{0.0, 0.0, std::numeric_limits<double>::quiet_NaN()},
    };
    REQUIRE_FALSE(idw_prepare_samples(garbage, cfg).has_value());

    std::vector<PipelinePoint> mixed = garbage;
    mixed.push_back(PipelinePoint{1.0, 2.0, 3.0});
    auto prep = idw_prepare_samples(mixed, cfg);
    REQUIRE(prep.has_value());
    REQUIRE(prep->size() == 1u);
    REQUIRE((*prep)[0].z == 3.0);

    std::vector<PipelinePoint> ok = {PipelinePoint{0.0, 0.0, 1.0}};
    IdwConfig bad;
    bad.power = 0.0;
    auto r = idw_prepare_samples(ok, bad);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  G-01 exactness
// =============================================================================
TEST_CASE("T-040 G-01: sigma == 0 interpolates exactly at sample locations") {
    const std::vector<RefSample>& s = demo_samples();
    const auto pts = to_points(s);

    for (const double power : {1.0, 2.0, 3.5}) {
        IdwConfig cfg;
        cfg.power = power;
        cfg.smooth = 0.0;
        IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
        for (const RefSample& p : s) {
            auto v = interp.evaluate(gs::core::Point2D{p.x, p.y});
            REQUIRE(v.has_value());
            REQUIRE(*v == p.z);
        }
    }

    // Duplicate location: the first coincident sample wins.
    std::vector<PipelinePoint> dup = {
        PipelinePoint{1.0, 1.0, 5.0},
        PipelinePoint{1.0, 1.0, 99.0},
        PipelinePoint{4.0, 0.0, 2.0},
    };
    IdwConfig cfg;
    cfg.power = 3.0;
    auto v = idw_interpolate_point(dup, gs::core::Point2D{1.0, 1.0}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(*v == 5.0);
}

TEST_CASE("T-040 G-01: exactness also holds for anisotropic and faulted models") {
    // Sample sitting at the query, with anisotropy and a fault between two
    // other samples: the coincident sample still wins exactly.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 2.5},
        PipelinePoint{-3.0, 0.0, -100.0},
        PipelinePoint{3.0, 0.0, 100.0},
    };
    IdwConfig cfg;
    cfg.power = 2.5;
    cfg.smooth = 0.0;
    cfg.anisotropy.ratio = 3.0;
    cfg.anisotropy.angle_degrees = 37.0;
    ConstraintLine fault;
    fault.vertices = {gs::core::Point2D{0.5, -5.0}, gs::core::Point2D{0.5, 5.0}};
    fault.is_fault = true;
    cfg.constraints.push_back(fault);

    auto v = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(*v == 2.5);
}

// =============================================================================
//  Mathematical definition against independent reference
// =============================================================================
TEST_CASE("T-040 matches the Doc 03 Sec. 3.1 weighted-mean formula") {
    const std::vector<RefSample>& s = demo_samples();
    const auto pts = to_points(s);

    const std::vector<gs::core::Point2D> queries = {
        {0.5, 0.5}, {-2.0, 4.0}, {2.5, 1.5}, {8.0, -3.0}, {1.25, 2.25},
    };

    for (const double power : {1.0, 2.0, 4.0}) {
        for (const double smooth : {0.0, 0.5, 2.0}) {
            IdwConfig cfg;
            cfg.power = power;
            cfg.smooth = smooth;
            IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
            for (const auto& q : queries) {
                const double expected = ref_idw(s, q.x, q.y, power, smooth, 1.0, 0.0);
                auto v = interp.evaluate(q);
                REQUIRE(v.has_value());
                REQUIRE(std::abs(*v - expected) <= 1e-12 * std::max(1.0, std::abs(expected)));
            }
        }
    }
}

TEST_CASE("T-040 smoothing is a distance offset, not a weight floor") {
    // Two samples 1 apart with values 0 and 10; query at the midpoint.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{-0.5, 0.0, 0.0},
        PipelinePoint{0.5, 0.0, 10.0},
        PipelinePoint{100.0, 100.0, 0.0},  // far, negligible weight
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.0;
    auto exact = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, cfg);
    REQUIRE(exact.has_value());
    // The far sample contributes ~3e-5 of relative weight to the midpoint.
    REQUIRE(std::abs(*exact - 5.0) < 1e-4);

    // With smoothing the value at a sample location is no longer exact.
    cfg.smooth = 1.5;
    auto at_sample = idw_interpolate_point(pts, gs::core::Point2D{-0.5, 0.0}, cfg);
    REQUIRE(at_sample.has_value());
    REQUIRE(*at_sample != 0.0);
    const double ref = ref_idw({{-0.5, 0.0, 0.0}, {0.5, 0.0, 10.0}, {100.0, 100.0, 0.0}},
                               0.0, 0.0, 2.0, 1.5, 1.0, 0.0);
    auto mid = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, cfg);
    REQUIRE(std::abs(*mid - ref) < 1e-12);

    // Smoothing attenuates the peak towards the sample value (10 -> less).
    REQUIRE(*at_sample < 10.0);
}

TEST_CASE("T-040 single sample reproduces its value everywhere") {
    std::vector<PipelinePoint> pts = {PipelinePoint{1.5, -2.5, 42.0}};
    IdwConfig cfg;
    cfg.power = 2.0;
    IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
    for (const auto& q : std::vector<gs::core::Point2D>{{0.0, 0.0}, {100.0, 100.0}}) {
        auto v = interp.evaluate(q);
        REQUIRE(v.has_value());
        REQUIRE(std::abs(*v - 42.0) < 1e-12);
    }
}

// =============================================================================
//  Anisotropy
// =============================================================================
TEST_CASE("T-040 anisotropic lag follows Doc 03 Sec. 1") {
    const Anisotropy a{2.0, 0.0};
    // ratio 2, angle 0: v = rho * dy, u = dx.
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {1, 0}, a) - 1.0) < 1e-15);
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {0, 1}, a) - 2.0) < 1e-15);
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {3, 4}, a) - std::sqrt(9.0 + 64.0)) < 1e-14);
    // Symmetric.
    REQUIRE(idw_anisotropic_lag({1, 2}, {3, -4}, a) == idw_anisotropic_lag({3, -4}, {1, 2}, a));

    // 90 degree rotation: u = dy, v = -rho * dx.
    const Anisotropy b{3.0, 90.0};
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {1, 0}, b) - 3.0) < 1e-14);
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {0, 1}, b) - 1.0) < 1e-14);

    // 45 degrees, ratio 1 (rotation is isometric -> plain Euclidean).
    const Anisotropy c{1.0, 45.0};
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {3, 4}, c) - 5.0) < 1e-14);
    REQUIRE(std::abs(idw_anisotropic_lag({0, 0}, {-2, 7}, c) - std::hypot(2.0, 7.0)) < 1e-14);
}

TEST_CASE("T-040 anisotropic weights match the reference weighted mean") {
    const std::vector<RefSample>& s = demo_samples();
    const auto pts = to_points(s);
    const std::vector<gs::core::Point2D> queries = {{0.5, 0.5}, {-2.0, 4.0}, {2.5, 1.5}};

    const std::vector<std::pair<double, double>> cases = {
        {2.0, 0.0}, {2.0, 30.0}, {5.0, 90.0}, {1.5, 135.0}, {4.0, -60.0},
    };
    for (const auto& [ratio, angle] : cases) {
        IdwConfig cfg;
        cfg.power = 2.0;
        cfg.smooth = 0.25;
        cfg.anisotropy.ratio = ratio;
        cfg.anisotropy.angle_degrees = angle;
        IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
        for (const auto& q : queries) {
            const double expected = ref_idw(s, q.x, q.y, 2.0, 0.25, ratio, angle);
            auto v = interp.evaluate(q);
            REQUIRE(v.has_value());
            REQUIRE(std::abs(*v - expected) <= 1e-12 * std::max(1.0, std::abs(expected)));
        }
    }
}

TEST_CASE("T-040 anisotropy compresses the minor axis: equal lag gives equal weight") {
    // ratio = 2, angle 0: a sample at +/-1 along y has lag 2, same as a sample
    // at +/-2 along x. Placing symmetric value pairs must give the midpoint.
    // Samples: (2,0)->10, (-2,0)->10, (0,1)->0, (0,-1)->0 with rho = 2.
    // All four have lag exactly 2 from the origin -> equal weights -> mean = 5.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{2.0, 0.0, 10.0}, PipelinePoint{-2.0, 0.0, 10.0},
        PipelinePoint{0.0, 1.0, 0.0},  PipelinePoint{0.0, -1.0, 0.0},
        PipelinePoint{9.0, 0.0, 18.0}, // far away, ratio 9/2
    };
    IdwConfig iso;   // isotropic: the y samples are much closer
    iso.power = 2.0;
    auto v_iso = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, iso);
    REQUIRE(v_iso.has_value());
    REQUIRE(*v_iso < 5.0);  // closer y samples (z = 0) dominate

    IdwConfig aniso;
    aniso.power = 2.0;
    aniso.anisotropy.ratio = 2.0;
    aniso.anisotropy.angle_degrees = 0.0;
    aniso.max_neighbors = 4;  // drop the far sample
    auto v_aniso = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, aniso);
    REQUIRE(v_aniso.has_value());
    REQUIRE(std::abs(*v_aniso - 5.0) < 1e-12);
}

TEST_CASE("T-040 rotated anisotropy matches clockwise-rotated synthetic data") {
    // Rotating the sample configuration by -theta is equivalent to changing
    // the angle by +theta (same relative geometry).
    const std::vector<RefSample>& s = demo_samples();
    const auto pts = to_points(s);
    const auto q = gs::core::Point2D{1.5, 0.75};

    IdwConfig a;
    a.power = 2.0;
    a.smooth = 0.1;
    a.anisotropy.ratio = 3.0;
    a.anisotropy.angle_degrees = 40.0;
    auto va = idw_interpolate_point(pts, q, a);
    REQUIRE(va.has_value());

    const double theta = 40.0 * kPi / 180.0;
    const double ct = std::cos(theta), st = std::sin(theta);
    std::vector<PipelinePoint> rot;
    for (const RefSample& p : s) {
        // rotate by -theta so that applying angle +theta recovers the frame
        rot.push_back(PipelinePoint{ct * p.x + st * p.y, -st * p.x + ct * p.y, p.z});
    }
    const gs::core::Point2D qr{ct * q.x + st * q.y, -st * q.x + ct * q.y};

    IdwConfig b;
    b.power = 2.0;
    b.smooth = 0.1;
    b.anisotropy.ratio = 3.0;
    b.anisotropy.angle_degrees = 0.0;
    auto vb = idw_interpolate_point(rot, qr, b);
    REQUIRE(vb.has_value());
    REQUIRE(std::abs(*va - *vb) < 1e-11);
}

// =============================================================================
//  Neighbourhood controls
// =============================================================================
TEST_CASE("T-040 max_neighbors keeps the k nearest by anisotropic lag") {
    // Five collinear samples at x = 1..5 with z = x; query at the origin.
    std::vector<PipelinePoint> pts;
    for (int i = 1; i <= 5; ++i) {
        pts.push_back(PipelinePoint{double(i), 0.0, double(i)});
    }
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.max_neighbors = 2;
    auto v = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, cfg);
    REQUIRE(v.has_value());
    // Nearest two are x = 1 (z = 1) and x = 2 (z = 2); weights 1 and 1/4.
    const double expected = (1.0 * 1.0 + 0.25 * 2.0) / 1.25;
    REQUIRE(std::abs(*v - expected) < 1e-12);

    // k = 0 means all samples.
    IdwConfig all;
    all.power = 2.0;
    all.max_neighbors = 0;
    auto v_all = idw_interpolate_point(pts, gs::core::Point2D{0.0, 0.0}, all);
    REQUIRE(v_all.has_value());
    double sw = 0.0, swz = 0.0;
    for (int i = 1; i <= 5; ++i) {
        const double w = 1.0 / double(i * i);
        sw += w;
        swz += w * double(i);
    }
    REQUIRE(std::abs(*v_all - swz / sw) < 1e-12);
    REQUIRE(std::abs(*v_all - *v) > 1e-3);
}

TEST_CASE("T-040 search_radius uses the anisotropic lag and yields NoData") {
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 1.0},
        PipelinePoint{0.0, 2.0, 5.0},
        PipelinePoint{4.0, 0.0, 9.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.search_radius = 2.5;
    // Query at (0.25, 0): lags are 0.25, sqrt(4.0625), 3.75. The third sample
    // (lag 3.75 > 2.5) is excluded, the first two are inside the radius.
    auto v = idw_interpolate_point(pts, gs::core::Point2D{0.25, 0.0}, cfg);
    REQUIRE(v.has_value());
    const double h0 = 0.25, h1 = std::sqrt(0.0625 + 4.0);
    const double w0 = 1.0 / (h0 * h0), w1 = 1.0 / (h1 * h1);
    const double expected = (w0 * 1.0 + w1 * 5.0) / (w0 + w1);
    REQUIRE(std::abs(*v - expected) < 1e-12);

    // Isotropic radius 2.5 excludes the sample at x = 4; with rho = 2 the lag
    // of both others is <= 4, so radius 4.5 admits (0,2) (lag 4) but not (4,0)?
    // With angle 0: lag(0,2)=4 and lag(4,0)=4 -> both admitted at radius 4.5.
    IdwConfig aniso;
    aniso.power = 2.0;
    aniso.anisotropy.ratio = 2.0;
    aniso.search_radius = 1.0;  // lag(0,2) = 4 > 1, lag(4,0) = 4 > 1
    const std::vector<PipelinePoint> far_pts = {PipelinePoint{0.0, 2.0, 5.0},
                                               PipelinePoint{4.0, 0.0, 9.0}};
    auto none = idw_interpolate_point(far_pts, gs::core::Point2D{0.0, 0.0}, aniso);
    REQUIRE(none.has_value());
    REQUIRE(is_nodata(*none));

    // Only the sample at lag exactly <= radius survives.
    aniso.search_radius = 1.0;
    const std::vector<PipelinePoint> near_pts = {PipelinePoint{0.5, 0.0, 7.0},
                                                PipelinePoint{0.0, 2.0, 5.0}};
    auto one = idw_interpolate_point(near_pts, gs::core::Point2D{0.0, 0.0}, aniso);
    REQUIRE(one.has_value());
    REQUIRE(std::abs(*one - 7.0) < 1e-12);
}

TEST_CASE("T-040 node with no candidate is NoData; non-finite query is NoData") {
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.search_radius = 0.5;
    std::vector<PipelinePoint> pts = {PipelinePoint{0.0, 0.0, 3.0}};
    auto v = idw_interpolate_point(pts, gs::core::Point2D{10.0, 10.0}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(is_nodata(*v));

    cfg.search_radius = 0.0;
    auto nan = idw_interpolate_point(
        pts, gs::core::Point2D{std::numeric_limits<double>::quiet_NaN(), 0.0}, cfg);
    REQUIRE(nan.has_value());
    REQUIRE(is_nodata(*nan));
    auto inf = idw_interpolate_point(
        pts, gs::core::Point2D{0.0, std::numeric_limits<double>::infinity()}, cfg);
    REQUIRE(inf.has_value());
    REQUIRE(is_nodata(*inf));
}

// =============================================================================
//  Faults (barriers)
// =============================================================================
TEST_CASE("T-040 fault barrier excludes samples across the fault") {
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 1.0},
        PipelinePoint{1.0, 0.0, 1.0},
        PipelinePoint{10.0, 0.0, 100.0},
        PipelinePoint{9.0, 0.0, 100.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    ConstraintLine fault;
    fault.vertices = {gs::core::Point2D{5.0, -5.0}, gs::core::Point2D{5.0, 5.0}};
    fault.is_fault = true;
    cfg.constraints.push_back(fault);

    // Unconstrained result is pulled to ~50-ish; constrained must be exactly 1.
    auto free_v = idw_interpolate_point(pts, gs::core::Point2D{0.5, 0.0}, cfg);
    cfg.constraints.clear();
    auto unconstrained = idw_interpolate_point(pts, gs::core::Point2D{0.5, 0.0}, cfg);
    REQUIRE(free_v.has_value());
    REQUIRE(unconstrained.has_value());
    REQUIRE(*free_v == 1.0);
    REQUIRE(*unconstrained > 1.1);

    // Right side sees only the z = 100 samples.
    cfg.constraints.push_back(fault);
    auto right = idw_interpolate_point(pts, gs::core::Point2D{9.5, 0.0}, cfg);
    REQUIRE(right.has_value());
    REQUIRE(*right == 100.0);

    // A finer symmetric check: mirrored samples on each side produce the
    // side's own mean, and the boundary does not leak.
    std::vector<PipelinePoint> sym = {
        PipelinePoint{4.0, 0.0, 2.0},
        PipelinePoint{6.0, 0.0, 8.0},
    };
    auto l = idw_interpolate_point(sym, gs::core::Point2D{3.0, 0.0}, cfg);
    auto r = idw_interpolate_point(sym, gs::core::Point2D{7.0, 0.0}, cfg);
    REQUIRE(*l == 2.0);
    REQUIRE(*r == 8.0);
}

TEST_CASE("T-040 polyline fault blocks only segments that cross it") {
    // L-shaped fault from (5,0) to (5,5) to (0,5). Node at (1,1) can see
    // (1,4) (no crossing) and (3,6) (crosses the horizontal leg) is excluded.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{1.0, 4.0, 3.0},
        PipelinePoint{3.0, 6.0, 50.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    ConstraintLine fault;
    fault.vertices = {gs::core::Point2D{5.0, 0.0}, gs::core::Point2D{5.0, 5.0},
                      gs::core::Point2D{0.0, 5.0}};
    fault.is_fault = true;
    cfg.constraints.push_back(fault);

    auto v = idw_interpolate_point(pts, gs::core::Point2D{1.0, 1.0}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(std::abs(*v - 3.0) < 1e-12);

    // Node above the horizontal leg sees (3,6)? Segment (2,7)->(3,6) does not
    // cross y = 5; the segment (2,7)-(1,4) is not tested. Check node (2,7)
    // sees (3,6) and (1,4)? (2,7)->(1,4) crosses y=5 at x=1.67 which is on the
    // horizontal leg [0,5] -> blocked. So only (3,6) remains.
    auto top = idw_interpolate_point(pts, gs::core::Point2D{2.0, 7.0}, cfg);
    REQUIRE(top.has_value());
    REQUIRE(std::abs(*top - 50.0) < 1e-12);
}

TEST_CASE("T-040 closed fault and sample on the fault line") {
    ConstraintLine ring;
    ring.vertices = {gs::core::Point2D{-2.0, -2.0}, gs::core::Point2D{2.0, -2.0},
                     gs::core::Point2D{2.0, 2.0}, gs::core::Point2D{-2.0, 2.0}};
    ring.closed = true;
    ring.is_fault = true;

    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 5.0},    // inside
        PipelinePoint{10.0, 0.0, 99.0},  // outside
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.constraints.push_back(ring);
    auto inside = idw_interpolate_point(pts, gs::core::Point2D{0.5, 0.0}, cfg);
    REQUIRE(inside.has_value());
    REQUIRE(*inside == 5.0);

    // Node outside the ring cannot see the inside sample, but sees the outer one.
    auto outside = idw_interpolate_point(pts, gs::core::Point2D{5.0, 0.0}, cfg);
    REQUIRE(outside.has_value());
    REQUIRE(*outside == 99.0);

    // Sample lying exactly on a fault segment is admitted (not a crossing).
    std::vector<PipelinePoint> on_fault = {PipelinePoint{2.0, 0.0, 7.0},
                                           PipelinePoint{0.0, 0.0, 1.0}};
    auto v = idw_interpolate_point(on_fault, gs::core::Point2D{0.5, 0.0}, cfg);
    // Segment (0.5,0)->(2,0) ends on the fault boundary at (2,0); proper
    // crossing semantics keep the endpoint-adjacent sample.
    REQUIRE(v.has_value());
    REQUIRE(*v > 1.0);
}

TEST_CASE("T-040 fault constraint does not affect isotropy or determinism") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 12; ++i) {
        pts.push_back(PipelinePoint{double(i) * 0.5, double(i % 3) * 0.25, double(i) * 0.5});
    }
    IdwConfig cfg;
    cfg.power = 3.0;
    cfg.smooth = 0.2;
    auto a = idw_interpolate_point(pts, gs::core::Point2D{1.0, 0.1}, cfg);
    auto b = idw_interpolate_point(pts, gs::core::Point2D{1.0, 0.1}, cfg);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    REQUIRE(*a == *b);
}

// =============================================================================
//  Breaklines
// =============================================================================
TEST_CASE("T-040 breakline Z supersedes nearby samples") {
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 1.0},
        PipelinePoint{4.0, 0.0, 4.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.0;
    cfg.breakline_tolerance = 0.1;

    ConstraintLine bl;
    bl.is_fault = false;
    bl.z = 9.0;
    bl.vertices = {gs::core::Point2D{-1.0, 0.05}, gs::core::Point2D{5.0, 0.05}};
    cfg.constraints.push_back(bl);

    auto interp = IdwInterpolator::create(pts, cfg);
    REQUIRE(interp.has_value());
    REQUIRE(interp->samples()[0].z == 9.0);
    REQUIRE(interp->samples()[1].z == 9.0);
    auto v = interp->evaluate(gs::core::Point2D{0.0, 0.0});
    REQUIRE(v.has_value());
    REQUIRE(*v == 9.0);

    // Superseding can be switched off.
    cfg.apply_breakline_supersede = false;
    auto interp2 = IdwInterpolator::create(pts, cfg);
    REQUIRE(interp2.has_value());
    REQUIRE(interp2->samples()[0].z == 1.0);
    REQUIRE(interp2->samples()[1].z == 4.0);
}

TEST_CASE("T-040 breakline priority: highest priority wins, later wins ties") {
    std::vector<PipelinePoint> pts = {PipelinePoint{0.0, 0.0, 1.0}};
    IdwConfig cfg;
    cfg.breakline_tolerance = 0.5;

    ConstraintLine low;
    low.is_fault = false;
    low.z = 10.0;
    low.priority = 1;
    low.vertices = {gs::core::Point2D{-1.0, 0.0}, gs::core::Point2D{1.0, 0.0}};

    ConstraintLine high;
    high.is_fault = false;
    high.z = 20.0;
    high.priority = 5;
    high.vertices = {gs::core::Point2D{-1.0, 0.1}, gs::core::Point2D{1.0, 0.1}};

    cfg.constraints = {high, low};
    auto interp = IdwInterpolator::create(pts, cfg);
    REQUIRE(interp.has_value());
    REQUIRE(interp->samples()[0].z == 20.0);

    // Equal priority: later line wins.
    ConstraintLine a = low;
    ConstraintLine b = low;
    a.z = 30.0;
    b.z = 40.0;
    a.priority = b.priority = 2;
    cfg.constraints = {a, b};
    auto interp2 = IdwInterpolator::create(pts, cfg);
    REQUIRE(interp2.has_value());
    REQUIRE(interp2->samples()[0].z == 40.0);
}

TEST_CASE("T-040 breaklines are traversable and a fault on the same polyline blocks") {
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 0.0},
        PipelinePoint{10.0, 0.0, 10.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.0;

    ConstraintLine line;
    line.vertices = {gs::core::Point2D{5.0, -5.0}, gs::core::Point2D{5.0, 5.0}};
    line.is_fault = false;   // breakline without Z: no barrier, no supersede
    cfg.constraints.push_back(line);

    auto v = idw_interpolate_point(pts, gs::core::Point2D{5.0, 0.0}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(std::abs(*v - 5.0) < 1e-12);  // sees both samples equally

    cfg.constraints[0].is_fault = true;   // now a barrier: neither sample is visible
    auto blocked = idw_interpolate_point(pts, gs::core::Point2D{5.0, 0.0}, cfg);
    REQUIRE(blocked.has_value());
    // Both segments end on the fault (node at x=5) -> not a proper crossing,
    // so both remain visible; the barrier matters for nodes off the line.
    auto off = idw_interpolate_point(pts, gs::core::Point2D{4.0, 0.0}, cfg);
    REQUIRE(off.has_value());
    REQUIRE(std::abs(*off - 0.0) < 1e-12);
}

// =============================================================================
//  Grid rasterisation
// =============================================================================
TEST_CASE("T-040 grid matches point evaluation at every node") {
    const auto pts = to_points(demo_samples());
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.5;
    cfg.anisotropy.ratio = 1.5;
    cfg.anisotropy.angle_degrees = 20.0;

    GridGeometry geom;
    geom.rows = 7;
    geom.cols = 9;
    geom.xmin = -2.0;
    geom.xmax = 6.0;
    geom.ymin = -3.0;
    geom.ymax = 3.0;

    auto grid = grid_idw(pts, geom, cfg);
    REQUIRE(grid.has_value());
    REQUIRE(grid->z.size() == geom.rows * geom.cols);
    REQUIRE(grid->geom.rows == geom.rows);
    REQUIRE(grid->geom.cols == geom.cols);

    IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
    for (std::uint64_t r = 0; r < geom.rows; ++r) {
        for (std::uint64_t c = 0; c < geom.cols; ++c) {
            const auto q = gs::core::Point2D{geom.x_at(c), geom.y_at(r)};
            auto v = interp.evaluate(q);
            REQUIRE(v.has_value());
            REQUIRE(grid->at(r, c) == *v);
        }
    }

    // Extents are recomputed from the values.
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for (double z : grid->z) {
        if (!is_nodata(z)) {
            lo = std::min(lo, z);
            hi = std::max(hi, z);
        }
    }
    REQUIRE(grid->zmin == lo);
    REQUIRE(grid->zmax == hi);
    REQUIRE(grid->nodata_count == 0u);
}

TEST_CASE("T-040 grid keeps row 0 at ymin and col 0 at xmin") {
    // Pure gradient along x: node value identifies its column.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 0.0},
        PipelinePoint{1.0, 0.0, 1.0},
        PipelinePoint{0.0, 1.0, 0.0},
        PipelinePoint{1.0, 1.0, 1.0},
    };
    IdwConfig cfg;
    cfg.power = 2.0;
    GridGeometry geom{3, 3, 0.0, 1.0, 0.0, 1.0};
    auto g = grid_idw(pts, geom, cfg);
    REQUIRE(g.has_value());
    for (std::uint64_t r = 0; r < 3; ++r) {
        REQUIRE(g->at(r, 0) < 0.5);
        REQUIRE(g->at(r, 2) > 0.5);
        REQUIRE(std::abs(g->at(r, 1) - 0.5) < 1e-12);
    }
    // Symmetry in y: the bottom and top rows coincide.
    for (std::uint64_t c = 0; c < 3; ++c) {
        REQUIRE(std::abs(g->at(0, c) - g->at(2, c)) < 1e-12);
    }
}

TEST_CASE("T-040 grid with search radius leaves NoData nodes and updates stats") {
    std::vector<PipelinePoint> pts = {PipelinePoint{0.0, 0.0, 3.0}};
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.search_radius = 1.0;
    GridGeometry geom{5, 5, 0.0, 4.0, 0.0, 4.0};
    auto g = grid_idw(pts, geom, cfg);
    REQUIRE(g.has_value());
    REQUIRE(g->at(0, 0) == 3.0);
    REQUIRE(is_nodata(g->at(4, 4)));
    REQUIRE(g->nodata_count > 0u);
    REQUIRE(g->zmin == 3.0);
    REQUIRE(g->zmax == 3.0);

    // radius 0.9 excludes every node except the sample itself (dx = 1).
    cfg.search_radius = 0.9;
    auto g2 = grid_idw(pts, geom, cfg);
    REQUIRE(g2.has_value());
    REQUIRE(g2->at(0, 0) == 3.0);
    REQUIRE(is_nodata(g2->at(0, 1)));
    REQUIRE(g2->nodata_count == 24u);
}

TEST_CASE("T-040 grid validation and cancellation") {
    std::vector<PipelinePoint> pts = {PipelinePoint{0.0, 0.0, 1.0}};
    IdwConfig cfg;

    GridGeometry bad;
    bad.rows = 0;
    bad.cols = 5;
    auto r = grid_idw(pts, bad, cfg);
    REQUIRE_FALSE(r.has_value());
    REQUIRE(r.error().code == ErrorCode::InvalidArgument);

    GridGeometry inverted{3, 3, 1.0, 0.0, 0.0, 1.0};
    REQUIRE_FALSE(grid_idw(pts, inverted, cfg).has_value());

    GridGeometry geom{20, 20, 0.0, 1.0, 0.0, 1.0};
    JobContext job;
    job.request_cancel();
    auto cancelled = grid_idw(pts, geom, cfg, job);
    REQUIRE_FALSE(cancelled.has_value());
    REQUIRE(cancelled.error().code == ErrorCode::Cancelled);

    JobContext job2;
    int progress_calls = 0;
    job2.set_progress_callback([&](double f, std::string_view) {
        REQUIRE(f >= 0.0);
        REQUIRE(f <= 1.0);
        ++progress_calls;
    });
    auto ok = grid_idw(pts, geom, cfg, job2);
    REQUIRE(ok.has_value());
    REQUIRE(progress_calls > 0);

    // Invalid geometry with zero-height extent (single row) is allowed.
    GridGeometry line{1, 5, 0.0, 4.0, 0.0, 0.0};
    auto lg = grid_idw(pts, line, cfg);
    REQUIRE(lg.has_value());
    REQUIRE(lg->z.size() == 5u);
}

TEST_CASE("T-040 uninitialised interpolator reports an error") {
    IdwInterpolator interp;
    REQUIRE_FALSE(interp.ready());
    auto v = interp.evaluate(gs::core::Point2D{0.0, 0.0});
    REQUIRE_FALSE(v.has_value());
    REQUIRE(v.error().code == ErrorCode::InvalidArgument);
    GridGeometry geom{2, 2, 0.0, 1.0, 0.0, 1.0};
    auto g = interp.grid(geom);
    REQUIRE_FALSE(g.has_value());
    REQUIRE(g.error().code == ErrorCode::InvalidArgument);
}

// =============================================================================
//  Batch + randomised cross-check against the brute-force reference
// =============================================================================
TEST_CASE("T-040 batch evaluation equals single evaluation and handles cancellation") {
    const auto pts = to_points(demo_samples());
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.3;
    IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);

    std::vector<gs::core::Point2D> queries;
    for (int i = 0; i < 600; ++i) {
        queries.push_back(gs::core::Point2D{-3.0 + 0.02 * i, 1.0 + 0.01 * i});
    }
    auto batch = interp.evaluate_batch(queries);
    REQUIRE(batch.has_value());
    REQUIRE(batch->size() == queries.size());
    for (std::size_t i = 0; i < queries.size(); ++i) {
        auto single = interp.evaluate(queries[i]);
        REQUIRE(single.has_value());
        REQUIRE((*batch)[i] == *single);
    }

    JobContext job;
    job.request_cancel();
    auto cancelled = interp.evaluate_batch(queries, &job);
    REQUIRE_FALSE(cancelled.has_value());
    REQUIRE(cancelled.error().code == ErrorCode::Cancelled);

    JobContext job2;
    auto ok = interp.evaluate_batch(queries, &job2);
    REQUIRE(ok.has_value());
}

TEST_CASE("T-040 randomised cross-check against the independent reference") {
    std::mt19937_64 rng(0x1D3E040ULL);
    std::uniform_real_distribution<double> xy(-5.0, 5.0);
    std::uniform_real_distribution<double> zv(-10.0, 10.0);
    std::uniform_real_distribution<double> pw(0.5, 4.0);
    std::uniform_real_distribution<double> sm(0.0, 1.5);
    std::uniform_real_distribution<double> ratio(1.0, 4.0);
    std::uniform_real_distribution<double> ang(-180.0, 180.0);

    for (int trial = 0; trial < 25; ++trial) {
        std::vector<RefSample> s;
        for (int i = 0; i < 15; ++i) s.push_back(RefSample{xy(rng), xy(rng), zv(rng)});
        const auto pts = to_points(s);

        IdwConfig cfg;
        cfg.power = pw(rng);
        cfg.smooth = sm(rng);
        cfg.anisotropy.ratio = ratio(rng);
        cfg.anisotropy.angle_degrees = ang(rng);
        if (trial % 3 == 0) cfg.max_neighbors = 6;

        IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
        for (int k = 0; k < 8; ++k) {
            const double qx = xy(rng);
            const double qy = xy(rng);
            double expected;
            if (cfg.max_neighbors == 0) {
                expected = ref_idw(s, qx, qy, cfg.power, cfg.smooth, cfg.anisotropy.ratio,
                                   cfg.anisotropy.angle_degrees);
            } else {
                // Reference with k nearest by anisotropic lag, ties by index.
                struct Item { double h; std::size_t idx; double z; };
                std::vector<Item> items;
                for (std::size_t i = 0; i < s.size(); ++i) {
                    items.push_back(Item{
                        ref_lag(RefSample{qx, qy, 0.0}, s[i], cfg.anisotropy.ratio,
                                cfg.anisotropy.angle_degrees),
                        i, s[i].z});
                }
                std::stable_sort(items.begin(), items.end(),
                                 [](const Item& a, const Item& b) { return a.h < b.h; });
                items.resize(cfg.max_neighbors);
                double sw = 0.0, swz = 0.0;
                for (const Item& it : items) {
                    const double d = std::sqrt(it.h * it.h + cfg.smooth * cfg.smooth);
                    const double w = 1.0 / std::pow(d, cfg.power);
                    sw += w;
                    swz += w * it.z;
                }
                expected = swz / sw;
            }
            auto v = interp.evaluate(gs::core::Point2D{qx, qy});
            REQUIRE(v.has_value());
            if (is_nodata(*v)) continue;
            REQUIRE(std::abs(*v - expected) <= 1e-9 * std::max(1.0, std::abs(expected)));
        }
    }
}

TEST_CASE("T-040 grid output is bit-identical across repeated runs and thread budgets") {
    const auto pts = to_points(demo_samples());
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.1;
    cfg.anisotropy.ratio = 2.0;
    cfg.anisotropy.angle_degrees = 15.0;
    GridGeometry geom{16, 16, -2.0, 6.0, -3.0, 5.0};

    JobContext j1(1);
    JobContext j2(4);
    auto g1 = grid_idw(pts, geom, cfg, j1);
    auto g2 = grid_idw(pts, geom, cfg, j2);
    REQUIRE(g1.has_value());
    REQUIRE(g2.has_value());
    REQUIRE(g1->z == g2->z);
}

// =============================================================================
//  Averaging property & interior bounds
// =============================================================================
TEST_CASE("T-040 IDW output stays within the convex hull of sample values") {
    const auto pts = to_points(demo_samples());
    IdwConfig cfg;
    cfg.power = 2.0;
    cfg.smooth = 0.75;
    IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);

    double zlo = std::numeric_limits<double>::infinity();
    double zhi = -std::numeric_limits<double>::infinity();
    for (const auto& p : pts) {
        zlo = std::min(zlo, p.z);
        zhi = std::max(zhi, p.z);
    }
    for (int i = 0; i < 40; ++i) {
        const double x = -5.0 + 0.25 * i;
        const double y = 3.0 - 0.2 * i;
        auto v = interp.evaluate(gs::core::Point2D{x, y});
        REQUIRE(v.has_value());
        REQUIRE(*v >= zlo - 1e-12);
        REQUIRE(*v <= zhi + 1e-12);
    }
}

TEST_CASE("T-040 constant data yields the constant everywhere") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 10; ++i) {
        pts.push_back(PipelinePoint{double(i), double(i * i % 7), 12.75});
    }
    IdwConfig cfg;
    cfg.power = 2.5;
    cfg.smooth = 0.4;
    cfg.anisotropy.ratio = 2.0;
    cfg.anisotropy.angle_degrees = 10.0;
    IdwInterpolator interp = *IdwInterpolator::create(pts, cfg);
    for (int i = 0; i < 10; ++i) {
        auto v = interp.evaluate(gs::core::Point2D{0.7 * i - 3.0, 0.3 * i + 1.0});
        REQUIRE(v.has_value());
        REQUIRE(std::abs(*v - 12.75) < 1e-11);
    }
}

TEST_CASE("T-040 linear data with huge exponent stays finite (no overflow)") {
    // Very large power and tiny distances: naive weights overflow; the
    // normalized weights must keep the result finite and within range.
    std::vector<PipelinePoint> pts = {
        PipelinePoint{0.0, 0.0, 1.0},
        PipelinePoint{1e-4, 0.0, 3.0},
        PipelinePoint{0.0, 1e-4, 2.0},
    };
    IdwConfig cfg;
    cfg.power = 200.0;
    cfg.smooth = 0.0;
    auto v = idw_interpolate_point(pts, gs::core::Point2D{1e-5, 1e-5}, cfg);
    REQUIRE(v.has_value());
    REQUIRE(std::isfinite(*v));
    REQUIRE(*v >= 1.0);
    REQUIRE(*v <= 3.0);
}
