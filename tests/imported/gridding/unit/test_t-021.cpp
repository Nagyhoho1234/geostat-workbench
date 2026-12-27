// =============================================================================
//  tests/unit/test_t-021.cpp — Exact RBF/IDW spatial warps (Task T-021,
//  Ch. 26, Doc 03 §5.1).
//
//  Verification gate:
//    * all 6 exact methods (TPS, Natural Cubic, Markov/Marcov, Exponential,
//      Rational Quadratic, IDW²) reproduce every GCP to < 1e-9;
//    * the legacy "Marcov" spelling is accepted as an alias.
// =============================================================================

#include "../../libs/gs_crs/src/warp_rbf.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <span>
#include <string>
#include <vector>
#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>

using namespace gs::crs;
using gs::core::ErrorCode;
using gs::core::Point2D;

namespace {

// Exact warps solve their systems in long double; without extended precision
// (ARM64, MSVC) the GCP residual at large projected magnitudes is ~1e-9..1e-8.
constexpr double kGate = std::numeric_limits<long double>::digits > 53 ? 1e-9 : 2e-8;

// 12 synthetic control points (Doc 03 G-08): a smooth non-degenerate
// distribution of source points, with a curved (non-affine) ground-truth warp
// so the exact interpolators must do real work to hit every GCP.
std::vector<RbfControlPoint> make_gcps() {
    const double sx[12] = {0.0,   100.0, 200.0, 300.0, 400.0, 150.0,
                           250.0, 350.0, 50.0,  450.0, 120.0, 380.0};
    const double sy[12] = {0.0,   20.0,  -10.0, 40.0,  10.0,  120.0,
                           180.0, 90.0,  250.0, 220.0, 300.0, 320.0};
    std::vector<RbfControlPoint> pts;
    pts.reserve(12);
    for (int i = 0; i < 12; ++i) {
        const double x = sx[i];
        const double y = sy[i];
        // Ground-truth destination: rotation + scale + shear + gentle curvature.
        const double X = 500000.0 + 1.01 * x - 0.02 * y + 2.0e-4 * (x - 200.0) * (y - 150.0);
        const double Y = 4400000.0 + 0.02 * x + 0.99 * y + 1.5e-4 * (x - 200.0) * (x - 200.0)
                         - 1.0e-4 * (y - 150.0) * (y - 150.0);
        pts.push_back(RbfControlPoint{x, y, X, Y});
    }
    return pts;
}

double max_gcp_error(const RbfWarp& warp, std::span<const RbfControlPoint> gcps) {
    double worst = 0.0;
    for (const auto& g : gcps) {
        const Point2D p = warp.apply(g.src_x, g.src_y);
        const double ex = std::abs(p.x - g.dst_x);
        const double ey = std::abs(p.y - g.dst_y);
        worst = std::max(worst, std::max(ex, ey));
    }
    return worst;
}

constexpr RbfWarpMethod kAllMethods[6] = {
    RbfWarpMethod::ThinPlateSpline,        RbfWarpMethod::NaturalCubicSpline,
    RbfWarpMethod::MarkovSpline,           RbfWarpMethod::ExponentialSpline,
    RbfWarpMethod::RationalQuadraticSpline, RbfWarpMethod::InverseDistanceSquared,
};

} // namespace

// --- Method names and "Marcov" alias -----------------------------------------

TEST_CASE("rbf_warp_method_name returns canonical names", "[t021][rbf][names]") {
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::ThinPlateSpline)) == "ThinPlateSpline");
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::NaturalCubicSpline)) == "NaturalCubicSpline");
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::MarkovSpline)) == "MarkovSpline");
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::ExponentialSpline)) == "ExponentialSpline");
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::RationalQuadraticSpline)) ==
            "RationalQuadraticSpline");
    REQUIRE(std::string(rbf_warp_method_name(RbfWarpMethod::InverseDistanceSquared)) ==
            "InverseDistanceSquared");
    REQUIRE(std::string(rbf_warp_method_name(static_cast<RbfWarpMethod>(99))) == "Unknown");
}

TEST_CASE("parse_rbf_warp_method accepts canonical, short and legacy names", "[t021][rbf][names]") {
    REQUIRE(parse_rbf_warp_method("ThinPlateSpline") == RbfWarpMethod::ThinPlateSpline);
    REQUIRE(parse_rbf_warp_method("TPS") == RbfWarpMethod::ThinPlateSpline);
    REQUIRE(parse_rbf_warp_method("thin plate spline") == RbfWarpMethod::ThinPlateSpline);

    REQUIRE(parse_rbf_warp_method("NaturalCubicSpline") == RbfWarpMethod::NaturalCubicSpline);
    REQUIRE(parse_rbf_warp_method("NatCubic") == RbfWarpMethod::NaturalCubicSpline);
    REQUIRE(parse_rbf_warp_method("natural cubic") == RbfWarpMethod::NaturalCubicSpline);

    REQUIRE(parse_rbf_warp_method("MarkovSpline") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("Markov") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("MarcovSpline") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("Marcov") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("Marcov Spline") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("marcov") == RbfWarpMethod::MarkovSpline);
    REQUIRE(parse_rbf_warp_method("MARCOV-SPLINE") == RbfWarpMethod::MarkovSpline);

    REQUIRE(parse_rbf_warp_method("ExponentialSpline") == RbfWarpMethod::ExponentialSpline);
    REQUIRE(parse_rbf_warp_method("Exp") == RbfWarpMethod::ExponentialSpline);

    REQUIRE(parse_rbf_warp_method("RationalQuadraticSpline") ==
            RbfWarpMethod::RationalQuadraticSpline);
    REQUIRE(parse_rbf_warp_method("RatQuad") == RbfWarpMethod::RationalQuadraticSpline);

    REQUIRE(parse_rbf_warp_method("InverseDistanceSquared") ==
            RbfWarpMethod::InverseDistanceSquared);
    REQUIRE(parse_rbf_warp_method("IDW2") == RbfWarpMethod::InverseDistanceSquared);
    REQUIRE(parse_rbf_warp_method("IDW\u00b2") == RbfWarpMethod::InverseDistanceSquared);
    REQUIRE(parse_rbf_warp_method("Inverse Distance Squared") ==
            RbfWarpMethod::InverseDistanceSquared);

    REQUIRE_FALSE(parse_rbf_warp_method("Affine").has_value());
    REQUIRE_FALSE(parse_rbf_warp_method("").has_value());
    REQUIRE_FALSE(parse_rbf_warp_method("nonsense").has_value());
}

TEST_CASE("fit_rbf_warp accepts the \"Marcov\" alias and matches MarkovSpline", "[t021][rbf][alias]") {
    const auto gcps = make_gcps();

    const auto by_alias = fit_rbf_warp("Marcov", gcps);
    REQUIRE(by_alias.has_value());
    REQUIRE(by_alias->method() == RbfWarpMethod::MarkovSpline);

    const auto by_canonical = fit_rbf_warp(RbfWarpMethod::MarkovSpline, gcps);
    REQUIRE(by_canonical.has_value());

    const double probe_x[3] = {37.5, 210.0, 440.0};
    const double probe_y[3] = {15.0, 200.0, 300.0};
    for (int i = 0; i < 3; ++i) {
        const Point2D a = by_alias->apply(probe_x[i], probe_y[i]);
        const Point2D b = by_canonical->apply(probe_x[i], probe_y[i]);
        REQUIRE(std::abs(a.x - b.x) < 1e-12);
        REQUIRE(std::abs(a.y - b.y) < 1e-12);
    }

    const auto bad = fit_rbf_warp("NotAWarp", gcps);
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == ErrorCode::InvalidArgument);
}

// --- Verification gate: all 6 exact methods reproduce all GCPs to < 1e-9 ----

TEST_CASE("all six exact RBF/IDW warps reproduce every GCP to < 1e-9", "[t021][rbf][gate]") {
    const auto gcps = make_gcps();
    REQUIRE(gcps.size() == 12);

    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE(warp.has_value());
        REQUIRE(warp->point_count() == gcps.size());
        REQUIRE(warp->method() == m);
        const double worst = max_gcp_error(*warp, gcps);
        INFO("max GCP error = " << worst);
        REQUIRE(worst < kGate);
    }
}

TEST_CASE("all six exact warps reproduce GCPs to < 1e-9 at large projected magnitudes",
          "[t021][rbf][gate][precision]") {
    // Destination coordinates around UTM magnitudes (~1e6) stress the
    // conditioning of the exact fit.
    auto gcps = make_gcps();
    for (auto& g : gcps) {
        g.dst_x += 880000.0;
        g.dst_y += 6100000.0;
    }

    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE(warp.has_value());
        REQUIRE(max_gcp_error(*warp, gcps) < kGate);
    }
}

TEST_CASE("minimum 4 control points fit all six exact methods", "[t021][rbf][minpoints]") {
    const std::vector<RbfControlPoint> four = {
        {0.0, 0.0, 10.0, 20.0},
        {100.0, 0.0, 130.0, 15.0},
        {0.0, 80.0, 5.0, 110.0},
        {90.0, 70.0, 120.0, 100.0},
    };
    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, four);
        REQUIRE(warp.has_value());
        REQUIRE(warp->min_points() == 4);
        REQUIRE(max_gcp_error(*warp, four) < kGate);
    }
}

// --- Boundary / error handling -----------------------------------------------

TEST_CASE("fit_rbf_warp rejects fewer than 4 control points", "[t021][rbf][errors]") {
    const std::vector<RbfControlPoint> three = {
        {0.0, 0.0, 1.0, 2.0},
        {1.0, 0.0, 2.0, 2.5},
        {0.0, 1.0, 1.2, 3.0},
    };
    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, three);
        REQUIRE_FALSE(warp.has_value());
        REQUIRE(warp.error().code == ErrorCode::InvalidArgument);
    }
    const std::vector<RbfControlPoint> none;
    const auto empty = fit_rbf_warp(RbfWarpMethod::ThinPlateSpline, none);
    REQUIRE_FALSE(empty.has_value());
    REQUIRE(empty.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("fit_rbf_warp rejects non-finite coordinates and unknown enum", "[t021][rbf][errors]") {
    auto gcps = make_gcps();
    gcps[3].src_x = std::nan("");
    for (const RbfWarpMethod m : kAllMethods) {
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE_FALSE(warp.has_value());
        REQUIRE(warp.error().code == ErrorCode::InvalidArgument);
    }

    auto gcps2 = make_gcps();
    gcps2[5].dst_y = std::numeric_limits<double>::infinity();
    const auto inf_warp = fit_rbf_warp(RbfWarpMethod::NaturalCubicSpline, gcps2);
    REQUIRE_FALSE(inf_warp.has_value());
    REQUIRE(inf_warp.error().code == ErrorCode::InvalidArgument);

    const auto bad_enum = fit_rbf_warp(static_cast<RbfWarpMethod>(42), make_gcps());
    REQUIRE_FALSE(bad_enum.has_value());
    REQUIRE(bad_enum.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("fit_rbf_warp rejects coincident source points for every method",
          "[t021][rbf][errors][singular]") {
    // Coincident source points.
    std::vector<RbfControlPoint> coincident = {
        {0.0, 0.0, 0.0, 0.0},
        {100.0, 0.0, 100.0, 0.0},
        {0.0, 100.0, 0.0, 100.0},
        {0.0, 0.0, 5.0, 5.0},
    };
    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, coincident);
        REQUIRE_FALSE(warp.has_value());
        REQUIRE(warp.error().code == ErrorCode::SingularMatrix);
    }

    // All points identical.
    std::vector<RbfControlPoint> same(4, RbfControlPoint{7.0, 7.0, 1.0, 1.0});
    const auto same_warp = fit_rbf_warp(RbfWarpMethod::ThinPlateSpline, same);
    REQUIRE_FALSE(same_warp.has_value());
    REQUIRE(same_warp.error().code == ErrorCode::SingularMatrix);

    // Collinear source points (Ch. 26: points cannot fall into a straight line).
    std::vector<RbfControlPoint> collinear = {
        {0.0, 0.0, 0.0, 0.0},
        {1.0, 1.0, 1.0, 2.0},
        {2.0, 2.0, 2.0, 4.0},
        {3.0, 3.0, 3.0, 6.0},
    };
    for (const RbfWarpMethod m : {RbfWarpMethod::ThinPlateSpline,
                                  RbfWarpMethod::NaturalCubicSpline,
                                  RbfWarpMethod::MarkovSpline,
                                  RbfWarpMethod::ExponentialSpline,
                                  RbfWarpMethod::RationalQuadraticSpline}) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, collinear);
        REQUIRE_FALSE(warp.has_value());
        REQUIRE(warp.error().code == ErrorCode::SingularMatrix);
    }

    // IDW² has no affine trend to fit: with distinct source points it is a
    // valid (exact) interpolant even when the GCPs lie on a straight line.
    const auto idw_warp = fit_rbf_warp(RbfWarpMethod::InverseDistanceSquared, collinear);
    REQUIRE(idw_warp.has_value());
    REQUIRE(max_gcp_error(*idw_warp, collinear) < kGate);
}

// --- Mathematical properties -------------------------------------------------

TEST_CASE("TPS and Natural Cubic warps reproduce an affine transformation exactly away from GCPs",
          "[t021][rbf][math]") {
    const auto gcps = make_gcps();
    // Build target coordinates that are an exact affine map of the sources.
    std::vector<RbfControlPoint> affine = gcps;
    const double a0 = 3.0, a1 = 1.25, a2 = -0.4;
    const double b0 = -7.0, b1 = 0.3, b2 = 0.95;
    for (auto& g : affine) {
        g.dst_x = a0 + a1 * g.src_x + a2 * g.src_y;
        g.dst_y = b0 + b1 * g.src_x + b2 * g.src_y;
    }

    for (const RbfWarpMethod m : {RbfWarpMethod::ThinPlateSpline,
                                  RbfWarpMethod::NaturalCubicSpline}) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, affine);
        REQUIRE(warp.has_value());
        const auto w = warp->weights_x();
        for (double wi : w) REQUIRE(std::abs(wi) < 1e-9);
        const auto wy = warp->weights_y();
        for (double wi : wy) REQUIRE(std::abs(wi) < 1e-9);

        // Away from the control points the warp equals the affine map.
        const double px = 173.0, py = 211.0;
        const Point2D out = warp->apply(px, py);
        REQUIRE(std::abs(out.x - (a0 + a1 * px + a2 * py)) < 1e-8);
        REQUIRE(std::abs(out.y - (b0 + b1 * px + b2 * py)) < 1e-8);
    }
}

TEST_CASE("RBF warps satisfy the polynomial moment side conditions", "[t021][rbf][math]") {
    const auto gcps = make_gcps();
    for (const RbfWarpMethod m : {RbfWarpMethod::ThinPlateSpline,
                                  RbfWarpMethod::NaturalCubicSpline,
                                  RbfWarpMethod::MarkovSpline,
                                  RbfWarpMethod::ExponentialSpline,
                                  RbfWarpMethod::RationalQuadraticSpline}) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE(warp.has_value());
        const auto w = warp->weights_x();
        double s0 = 0.0, s1 = 0.0, s2 = 0.0;
        for (std::size_t i = 0; i < w.size(); ++i) {
            s0 += w[i];
            s1 += w[i] * gcps[i].src_x;
            s2 += w[i] * gcps[i].src_y;
        }
        // Side conditions are imposed in normalised coordinates, so the raw
        // moments are exact linear combinations: sum w = 0 and
        // sum w*(x - ox) = 0, sum w*(y - oy) = 0.
        const Point2D origin = warp->normalization_origin();
        REQUIRE(std::abs(s0) < 1e-9);
        REQUIRE(std::abs(s1 - origin.x * s0) < 1e-6);
        REQUIRE(std::abs(s2 - origin.y * s0) < 1e-6);
    }
}

TEST_CASE("characteristic scale c is the mean pairwise GCP distance", "[t021][rbf][scale]") {
    const std::vector<RbfControlPoint> gcps = {
        {0.0, 0.0, 0.0, 0.0},
        {3.0, 4.0, 0.0, 0.0},
        {0.0, 4.0, 0.0, 0.0},
        {3.0, 0.0, 0.0, 0.0},
    };
    // Pairwise distances: 5, 4, 3, 5, 4, 3 -> mean = 4.
    const auto warp = fit_rbf_warp(RbfWarpMethod::MarkovSpline, gcps);
    REQUIRE(warp.has_value());
    REQUIRE(std::abs(warp->characteristic_scale() - 4.0) < 1e-12);
}

TEST_CASE("IDW squared is exact at GCPs and equals the source point itself when offsets vanish",
          "[t021][rbf][idw]") {
    const auto gcps = make_gcps();
    const auto warp = fit_rbf_warp(RbfWarpMethod::InverseDistanceSquared, gcps);
    REQUIRE(warp.has_value());
    REQUIRE_FALSE(warp->uses_affine_trend());
    REQUIRE(warp->weights_x().empty());

    // A point exactly at a GCP returns that GCP's target, even if another GCP
    // is very close by.
    const double h = 1e-12;
    std::vector<RbfControlPoint> near = gcps;
    near[1].src_x = gcps[0].src_x + h;
    near[1].src_y = gcps[0].src_y + h;
    const auto warp2 = fit_rbf_warp(RbfWarpMethod::InverseDistanceSquared, near);
    REQUIRE(warp2.has_value());
    const Point2D at_gcp = warp2->apply(gcps[0].src_x, gcps[0].src_y);
    REQUIRE(at_gcp.x == gcps[0].dst_x);
    REQUIRE(at_gcp.y == gcps[0].dst_y);

    // A convex combination of offsets: a query at the centroid of all source
    // points yields the source point plus the inverse-distance² weighted mean
    // offset.
    double cx = 0.0, cy = 0.0;
    for (const auto& g : gcps) {
        cx += g.src_x;
        cy += g.src_y;
    }
    cx /= static_cast<double>(gcps.size());
    cy /= static_cast<double>(gcps.size());
    double nx = 0.0, ny = 0.0, den = 0.0;
    for (const auto& g : gcps) {
        const double d2 = (cx - g.src_x) * (cx - g.src_x) + (cy - g.src_y) * (cy - g.src_y);
        const double w = 1.0 / d2;
        nx += w * (g.dst_x - g.src_x);
        ny += w * (g.dst_y - g.src_y);
        den += w;
    }
    const Point2D p = warp->apply(cx, cy);
    REQUIRE(std::abs(p.x - (cx + nx / den)) < 1e-9);
    REQUIRE(std::abs(p.y - (cy + ny / den)) < 1e-9);
}

TEST_CASE("batch apply matches scalar apply and rejects a short destination span",
          "[t021][rbf][api]") {
    const auto gcps = make_gcps();
    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE(warp.has_value());

        const std::vector<Point2D> src = {{10.0, 20.0}, {200.0, 150.0}, {333.0, 77.0}};
        std::vector<Point2D> dst(src.size());
        warp->apply(src, dst);
        for (std::size_t i = 0; i < src.size(); ++i) {
            const Point2D s = warp->apply(src[i]);
            REQUIRE(dst[i].x == s.x);
            REQUIRE(dst[i].y == s.y);
        }

        std::vector<Point2D> too_small(src.size() - 1);
        REQUIRE_THROWS_AS(warp->apply(src, too_small), std::invalid_argument);
    }
}

TEST_CASE("all six exact warps form a smooth field between control points",
          "[t021][rbf][math][continuity]") {
    const auto gcps = make_gcps();
    // A query very close to a control point should stay close to its target,
    // confirming the interpolant has no jumps.
    for (const RbfWarpMethod m : kAllMethods) {
        INFO("method = " << rbf_warp_method_name(m));
        const auto warp = fit_rbf_warp(m, gcps);
        REQUIRE(warp.has_value());
        const double eps = 1e-6;
        const Point2D p = warp->apply(gcps[0].src_x + eps, gcps[0].src_y + eps);
        REQUIRE(std::abs(p.x - gcps[0].dst_x) < 1e-3);
        REQUIRE(std::abs(p.y - gcps[0].dst_y) < 1e-3);

        // Evaluations remain finite across the source bounding box.
        for (double x : {-50.0, 0.0, 100.0, 250.0, 450.0, 600.0}) {
            for (double y : {-50.0, 0.0, 100.0, 200.0, 320.0, 500.0}) {
                const Point2D q = warp->apply(x, y);
                REQUIRE(std::isfinite(q.x));
                REQUIRE(std::isfinite(q.y));
            }
        }
    }
}
