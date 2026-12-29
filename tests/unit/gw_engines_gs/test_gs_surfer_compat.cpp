// GW-ADAPT behaviours of the copied gs_gridding code that make results
// Surfer-compatible (E-V-7 / E11, docs/validation/findings.md V-F4, V-F5, V-F9,
// decision D48), and the gs.* service options that select them. Each is
// opt-in: the defaults stay Gridding Studio's. Surfer parity itself is checked
// against stored Surfer grids in tests/parity/surfer/test_parity_surfer_methods.cpp.
#include "gs_bridge.hpp"
#include "gs_interpolators.hpp"

#include "gw/engines/services.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace gw;
using namespace gw::engines;
namespace gg = gs::gridding;
using json = nlohmann::json;
using Catch::Approx;

namespace {

std::vector<gg::PipelinePoint> scattered(std::size_t n, std::uint32_t seed, double (*f)(double, double)) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    std::vector<gg::PipelinePoint> pts;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = u(rng), y = u(rng);
        pts.push_back({x, y, f(x, y)});
    }
    return pts;
}

double wavy(double x, double y) { return std::sin(x / 13.0) * 40.0 + std::cos(y / 7.0) * 25.0; }

gs::core::GridGeometry geom(std::uint64_t cols, std::uint64_t rows, double x0, double x1, double y0, double y1) {
    gs::core::GridGeometry g;
    g.cols = cols;
    g.rows = rows;
    g.xmin = x0;
    g.xmax = x1;
    g.ymin = y0;
    g.ymax = y1;
    return g;
}

json resolved(std::string_view id, const json& o) {
    ServiceRegistry r;
    register_gs_services(r);
    auto svc = r.create<IInterpolator>(id);
    REQUIRE(svc);
    auto res = resolve_interpolation_options(svc->parameters(), o);
    REQUIRE(res);
    return *res;
}

}  // namespace

// ---- RBF (V-F4) ---------------------------------------------------------------------------------

TEST_CASE("RBF polynomial term: side conditions, exactness and reproduced polynomials", "[gs][rbf][surfer]") {
    const auto pts = scattered(40, 7, wavy);
    for (auto kernel : {gg::RbfKernel::Multiquadric, gg::RbfKernel::InverseMultiquadric, gg::RbfKernel::Multilog,
                        gg::RbfKernel::NaturalCubic, gg::RbfKernel::ThinPlateSpline}) {
        for (auto poly : {gg::RbfPolynomial::Constant, gg::RbfPolynomial::Linear}) {
            gg::RbfConfig c;
            c.kernel = kernel;
            c.auto_r_squared = false;
            c.r_squared = 40.0;
            c.polynomial = poly;
            auto m = gg::fit_rbf(pts, c);
            INFO("kernel " << int(kernel) << " polynomial " << int(poly));
            REQUIRE(m);
            CHECK(m->polynomial == poly);
            double sw = 0.0, swx = 0.0, swy = 0.0, scale = 0.0;
            for (std::size_t i = 0; i < pts.size(); ++i) {
                sw += m->weights[i];
                swx += m->weights[i] * pts[i].x;
                swy += m->weights[i] * pts[i].y;
                scale = std::max(scale, std::abs(m->weights[i]) * 100.0);
                CHECK(m->evaluate(pts[i].x, pts[i].y) == Approx(pts[i].z).margin(1e-6));   // exact interpolator
            }
            CHECK(std::abs(sw) <= 1e-9 * scale);
            if (poly == gg::RbfPolynomial::Linear) {
                CHECK(std::abs(swx) <= 1e-8 * scale * 100.0);
                CHECK(std::abs(swy) <= 1e-8 * scale * 100.0);
            } else {
                CHECK(m->poly_a == 0.0);
                CHECK(m->poly_b == 0.0);
            }
        }
    }
    // A constant field is reproduced exactly with a constant term, a plane with a linear term
    // (all weights ~0), also far from the data, where an interpolant without them drifts.
    auto plane = scattered(25, 3, [](double x, double y) { return 3.0 + 0.5 * x - 0.25 * y; });
    gg::RbfConfig lin;
    lin.kernel = gg::RbfKernel::ThinPlateSpline;
    lin.auto_r_squared = false;
    lin.r_squared = 10.0;
    lin.polynomial = gg::RbfPolynomial::Linear;
    auto ml = gg::fit_rbf(plane, lin);
    REQUIRE(ml);
    CHECK(ml->evaluate(250.0, -80.0) == Approx(3.0 + 125.0 + 20.0).margin(1e-6));
    auto flat = scattered(25, 4, [](double, double) { return 7.5; });
    gg::RbfConfig cst;
    cst.r_squared = 10.0;
    cst.auto_r_squared = false;
    cst.polynomial = gg::RbfPolynomial::Constant;
    auto mc = gg::fit_rbf(flat, cst);
    REQUIRE(mc);
    CHECK(mc->evaluate(-300.0, 400.0) == Approx(7.5).margin(1e-9));
    CHECK(mc->poly_c == Approx(7.5).margin(1e-9));
    // Linear needs three samples.
    lin.polynomial = gg::RbfPolynomial::Linear;
    CHECK(!gg::fit_rbf(std::span(plane).first(2), lin));
}

TEST_CASE("RBF default config is Gridding Studio's (no polynomial, its R^2)", "[gs][rbf][surfer]") {
    const auto pts = scattered(30, 11, wavy);
    gg::RbfConfig c;
    CHECK(c.polynomial == gg::RbfPolynomial::None);
    CHECK(c.r_squared_rule == gg::RbfRSquaredRule::GriddingStudio);
    auto m = gg::fit_rbf(pts, c);
    REQUIRE(m);
    CHECK(m->poly_c == 0.0);
    double xmn = 1e300, xmx = -1e300, ymn = 1e300, ymx = -1e300;
    for (const auto& p : pts) {
        xmn = std::min(xmn, p.x);
        xmx = std::max(xmx, p.x);
        ymn = std::min(ymn, p.y);
        ymx = std::max(ymx, p.y);
    }
    const double gs_r2 = ((xmx - xmn) * (xmx - xmn) + (ymx - ymn) * (ymx - ymn)) / (25.0 * 30.0);
    CHECK(m->r_squared == Approx(gs_r2).epsilon(1e-14));
    // Surfer: same extent formula, two significant digits.
    c.r_squared_rule = gg::RbfRSquaredRule::Surfer;
    auto ms = gg::fit_rbf(pts, c);
    REQUIRE(ms);
    CHECK(ms->r_squared == gg::rbf_round_two_significant(gs_r2));
    // Surfer's rule uses the input coordinates also with anisotropy (Gridding Studio: working space).
    c.anisotropy = {3.0, 40.0};
    auto ma = gg::fit_rbf(pts, c);
    REQUIRE(ma);
    CHECK(ma->r_squared == ms->r_squared);
}

TEST_CASE("rbf_round_two_significant", "[gs][rbf][surfer]") {
    CHECK(gg::rbf_round_two_significant(76276.20428) == Approx(76000.0).epsilon(1e-15));
    CHECK(gg::rbf_round_two_significant(0.1066666667) == Approx(0.11).epsilon(1e-15));
    CHECK(gg::rbf_round_two_significant(9.96) == Approx(10.0).epsilon(1e-15));
    CHECK(gg::rbf_round_two_significant(1234.0) == Approx(1200.0).epsilon(1e-15));
    CHECK(gg::rbf_round_two_significant(3.0e-7) == Approx(3.0e-7).epsilon(1e-15));
    CHECK(gg::rbf_round_two_significant(0.0) == 0.0);
}

TEST_CASE("gs.rbf surfer_compatible selects Surfer's polynomial per kernel and its R^2 rule", "[gs][rbf][surfer]") {
    for (const char* k : {"multiquadric", "inverse_multiquadric", "multilog", "natural_cubic", "thin_plate_spline"}) {
        const auto off = gsadapt::rbf_config(resolved(ids::kGsRbf, json{{"kernel", k}}));
        CHECK(off.polynomial == gg::RbfPolynomial::None);
        CHECK(off.r_squared_rule == gg::RbfRSquaredRule::GriddingStudio);
        const auto on = gsadapt::rbf_config(resolved(ids::kGsRbf, json{{"kernel", k}, {"surfer_compatible", true}}));
        CHECK(on.polynomial == gg::rbf_surfer_polynomial(on.kernel));
        CHECK(on.r_squared_rule == gg::RbfRSquaredRule::Surfer);
    }
    CHECK(gg::rbf_surfer_polynomial(gg::RbfKernel::Multiquadric) == gg::RbfPolynomial::Constant);
    CHECK(gg::rbf_surfer_polynomial(gg::RbfKernel::InverseMultiquadric) == gg::RbfPolynomial::Constant);
    CHECK(gg::rbf_surfer_polynomial(gg::RbfKernel::Multilog) == gg::RbfPolynomial::Linear);
    CHECK(gg::rbf_surfer_polynomial(gg::RbfKernel::NaturalCubic) == gg::RbfPolynomial::Linear);
    CHECK(gg::rbf_surfer_polynomial(gg::RbfKernel::ThinPlateSpline) == gg::RbfPolynomial::Linear);
}

// ---- minimum curvature (V-F5) -------------------------------------------------------------------

TEST_CASE("Minimum curvature ExtendGrid = solving on the extended lattice and cropping", "[gs][mincurv][surfer]") {
    // data spread over [0, 100]^2, grid window [30, 60] x [20, 50] at spacing 2.5
    const auto pts = scattered(30, 5, wavy);
    gg::MinCurvatureConfig c;
    c.geom = geom(13, 13, 30.0, 60.0, 20.0, 50.0);
    c.tolerance = 1e-9;
    c.max_iterations = 4000;
    c.threads = 1;
    gs::core::JobContext job;
    auto ign = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(ign);
    CHECK(ign->extended_cols == 13);
    CHECK(ign->extended_rows == 13);
    c.outside_data = gg::MinCurvatureOutsideData::ExtendGrid;
    auto ext = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(ext);
    REQUIRE(ext->grid.z.size() == 169u);
    CHECK(ext->grid.geom.cols == 13);
    CHECK(ext->constrained_nodes > ign->constrained_nodes);   // the outside data are used
    // the same lattice built by hand: columns/rows of the extreme data, rounded to nodes
    long long c0 = 0, c1 = 12, r0 = 0, r1 = 12;
    for (const auto& p : pts) {
        c0 = std::min(c0, std::llround((p.x - 30.0) / 2.5));
        c1 = std::max(c1, std::llround((p.x - 30.0) / 2.5));
        r0 = std::min(r0, std::llround((p.y - 20.0) / 2.5));
        r1 = std::max(r1, std::llround((p.y - 20.0) / 2.5));
    }
    CHECK(ext->extended_cols == static_cast<std::uint64_t>(c1 - c0 + 1));
    CHECK(ext->extended_rows == static_cast<std::uint64_t>(r1 - r0 + 1));
    gg::MinCurvatureConfig big = c;
    big.outside_data = gg::MinCurvatureOutsideData::Ignore;
    big.geom = geom(static_cast<std::uint64_t>(c1 - c0 + 1), static_cast<std::uint64_t>(r1 - r0 + 1),
                    30.0 + 2.5 * double(c0), 30.0 + 2.5 * double(c1), 20.0 + 2.5 * double(r0), 20.0 + 2.5 * double(r1));
    auto full = gg::grid_minimum_curvature(pts, big, job);
    REQUIRE(full);
    double worst = 0.0;
    for (std::uint64_t r = 0; r < 13; ++r)
        for (std::uint64_t cc = 0; cc < 13; ++cc)
            worst = std::max(worst, std::abs(ext->grid.z[r * 13 + cc] -
                                             full->grid.z[(r - static_cast<std::uint64_t>(r0)) * big.geom.cols + cc -
                                                          static_cast<std::uint64_t>(c0)]));
    CHECK(worst <= 1e-9 * 100.0);   // same solve; the plane is evaluated at equal node coordinates
}

TEST_CASE("Minimum curvature ExtendGrid changes nothing when every datum is on the grid", "[gs][mincurv][surfer]") {
    const auto pts = scattered(25, 9, wavy);
    gg::MinCurvatureConfig c;
    c.geom = geom(21, 21, 0.0, 100.0, 0.0, 100.0);
    c.tolerance = 1e-8;
    c.threads = 1;
    gs::core::JobContext job;
    auto a = gg::grid_minimum_curvature(pts, c, job);
    c.outside_data = gg::MinCurvatureOutsideData::ExtendGrid;
    auto b = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->grid.z == b->grid.z);
    CHECK(b->extended_cols == 21);
}

TEST_CASE("Minimum curvature ExtendGrid refuses an oversized lattice", "[gs][mincurv][surfer]") {
    std::vector<gg::PipelinePoint> pts{{0.0, 0.0, 1.0}, {1.0, 1.0, 2.0}, {1e7, 1e7, 3.0}};
    gg::MinCurvatureConfig c;
    c.geom = geom(11, 11, 0.0, 1.0, 0.0, 1.0);
    c.outside_data = gg::MinCurvatureOutsideData::ExtendGrid;
    gs::core::JobContext job;
    auto r = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(!r);
    CHECK(r.error().code == gs::core::ErrorCode::InvalidArgument);
}

TEST_CASE("gs.min_curvature use_outside_data maps to ExtendGrid and says so", "[gs][mincurv][surfer]") {
    const auto g = geom(5, 5, 0.0, 1.0, 0.0, 1.0);
    CHECK(gsadapt::min_curvature_config(resolved(ids::kGsMinCurvature, json::object()), g).outside_data ==
          gg::MinCurvatureOutsideData::Ignore);
    CHECK(gsadapt::min_curvature_config(resolved(ids::kGsMinCurvature, json{{"use_outside_data", true}}), g)
              .outside_data == gg::MinCurvatureOutsideData::ExtendGrid);
}

TEST_CASE("Minimum curvature surfer_compatible: residual at the datum, default off", "[gs][mincurv][surfer]") {
    CHECK_FALSE(gg::MinCurvatureConfig{}.surfer_compatible);
    CHECK_FALSE(gg::MinCurvatureSolverConfig{}.fixed_edge_ghost_on_plane);
    // data exactly on a plane, off the nodes: Surfer's residual z - P(x_k, y_k)
    // is 0 for every datum, so the grid is the plane; Gridding Studio's
    // residual at the node (z - P(node)) bends it.
    auto plane = [](double x, double y) { return 3.0 + 0.5 * x - 0.25 * y; };
    std::vector<gg::PipelinePoint> pts;
    std::mt19937 rng(17);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    for (int k = 0; k < 40; ++k) {
        const double x = u(rng), y = u(rng);
        pts.push_back({x, y, plane(x, y)});
    }
    gg::MinCurvatureConfig c;
    c.geom = geom(21, 21, 0.0, 100.0, 0.0, 100.0);
    c.tolerance = 1e-10;
    c.max_iterations = 20000;
    c.threads = 1;
    gs::core::JobContext job;
    auto gs_res = gg::grid_minimum_curvature(pts, c, job);
    c.surfer_compatible = true;
    auto sc_res = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(gs_res);
    REQUIRE(sc_res);
    double gs_worst = 0.0, sc_worst = 0.0;
    for (std::uint64_t r = 0; r < 21; ++r) {
        for (std::uint64_t col = 0; col < 21; ++col) {
            const double p = plane(c.geom.x_at(col), c.geom.y_at(r));
            gs_worst = std::max(gs_worst, std::abs(gs_res->grid.z[r * 21 + col] - p));
            sc_worst = std::max(sc_worst, std::abs(sc_res->grid.z[r * 21 + col] - p));
        }
    }
    CHECK(sc_worst <= 1e-9);
    CHECK(gs_worst > 1e-3);
    // combines with ExtendGrid (data outside the window)
    c.geom = geom(11, 11, 30.0, 60.0, 30.0, 60.0);
    c.outside_data = gg::MinCurvatureOutsideData::ExtendGrid;
    auto both = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(both);
    CHECK(both->extended_cols > 11);
    for (std::uint64_t r = 0; r < 11; ++r)
        for (std::uint64_t col = 0; col < 11; ++col)
            CHECK(both->grid.z[r * 11 + col] == Approx(plane(c.geom.x_at(col), c.geom.y_at(r))).margin(1e-9));
}

TEST_CASE("Minimum curvature surfer_compatible: ghost of a fixed edge node lies on the plane",
          "[gs][mincurv][surfer]") {
    // Data on the grid's nodes, some on the edge: the residual rule is the
    // same in both modes, so any difference comes from the edge ghost rule.
    const auto g = geom(11, 11, 0.0, 10.0, 0.0, 10.0);
    std::vector<gg::PipelinePoint> pts{{0, 0, 5}, {10, 0, -3}, {0, 10, 2}, {10, 10, 7}, {5, 0, 9},
                                       {0, 6, -4}, {4, 4, 1}, {7, 3, 6}, {3, 8, -2}};
    gg::MinCurvatureConfig c;
    c.geom = g;
    c.tolerance = 1e-10;
    c.max_iterations = 20000;
    c.threads = 1;
    gs::core::JobContext job;
    auto a = gg::grid_minimum_curvature(pts, c, job);
    c.surfer_compatible = true;
    auto b = gg::grid_minimum_curvature(pts, c, job);
    REQUIRE(a);
    REQUIRE(b);
    double worst = 0.0;
    for (std::size_t k = 0; k < a->grid.z.size(); ++k) worst = std::max(worst, std::abs(a->grid.z[k] - b->grid.z[k]));
    CHECK(worst > 1e-3);
    for (const auto& p : pts) {   // both honour the data
        const std::size_t k = static_cast<std::size_t>(p.y) * 11 + static_cast<std::size_t>(p.x);
        CHECK(a->grid.z[k] == Approx(p.z).margin(1e-9));
        CHECK(b->grid.z[k] == Approx(p.z).margin(1e-9));
    }
}

TEST_CASE("gs.min_curvature surfer_compatible maps to the Surfer formulation", "[gs][mincurv][surfer]") {
    const auto g = geom(5, 5, 0.0, 1.0, 0.0, 1.0);
    CHECK_FALSE(gsadapt::min_curvature_config(resolved(ids::kGsMinCurvature, json::object()), g).surfer_compatible);
    const auto c = gsadapt::min_curvature_config(resolved(ids::kGsMinCurvature, json{{"surfer_compatible", true}}), g);
    CHECK(c.surfer_compatible);
    CHECK(c.outside_data == gg::MinCurvatureOutsideData::Ignore);   // independent of use_outside_data
}

// ---- natural neighbour (V-F9) -------------------------------------------------------------------

TEST_CASE("Natural neighbour reproduces a plane next to a long hull edge (clipped-cell fix)",
          "[gs][natneigh][surfer]") {
    // Sibson coordinates reproduce linear functions exactly. Close to the long
    // bottom edge the new Voronoi cell of a node reaches ~L^2 / d below it,
    // far beyond the old fixed clipping box (2 x the data extent), whose
    // truncation broke the linear precision (Gridding Studio 8f44ab1).
    auto plane = [](double x, double y) { return 1.0 + 2.0 * x + 3.0 * y; };
    std::vector<gg::PipelinePoint> pts;
    const double xy[][2] = {{0.0, 0.0}, {100.0, 0.0}, {100.0, 100.0}, {0.0, 100.0},
                            {50.0, 50.0}, {20.0, 70.0}, {80.0, 30.0}};
    for (const auto& q : xy) pts.push_back({q[0], q[1], plane(q[0], q[1])});
    const auto g = geom(50, 6, 1.0, 99.0, 0.05, 0.55);
    gs::core::JobContext job;
    auto r = gg::grid_natural_neighbor(pts, g, gg::NatNeighConfig{}, job);
    REQUIRE(r);
    double worst = 0.0;
    for (std::uint64_t row = 0; row < g.rows; ++row)
        for (std::uint64_t col = 0; col < g.cols; ++col) {
            const double z = r->z[row * g.cols + col];
            REQUIRE(std::isfinite(z));
            worst = std::max(worst, std::abs(z - plane(g.x_at(col), g.y_at(row))));
        }
    CHECK(worst <= 1e-9 * 500.0);
}


TEST_CASE("Natural neighbour hull margin blanks nodes near the hull only", "[gs][natneigh][surfer]") {
    // square hull [0, 10]^2 plus interior data; grid spacing 1 over [-2, 12]
    std::vector<gg::PipelinePoint> pts{{0, 0, 1}, {10, 0, 2}, {10, 10, 3}, {0, 10, 4}, {5, 5, 5}, {3, 7, 6}, {7, 2, 7}};
    const auto g = geom(57, 57, -2.0, 12.0, -2.0, 12.0);   // spacing 0.25
    gg::NatNeighConfig c;
    gs::core::JobContext job;
    auto plain = gg::grid_natural_neighbor(pts, g, c, job);
    REQUIRE(plain);
    c.hull_margin_cells = gg::kNatNeighSurferHullMargin;   // 0.4 x 0.25 = 0.1
    auto surf = gg::grid_natural_neighbor(pts, g, c, job);
    REQUIRE(surf);
    std::size_t newly_blank = 0;
    for (std::uint64_t r = 0; r < g.rows; ++r) {
        for (std::uint64_t col = 0; col < g.cols; ++col) {
            const std::size_t k = r * g.cols + col;
            const double x = g.x_at(col), y = g.y_at(r);
            const double d = std::min({x, 10.0 - x, y, 10.0 - y});   // distance to the square's boundary (inside)
            const bool in = x >= 0.0 && x <= 10.0 && y >= 0.0 && y <= 10.0;
            if (!in) {
                CHECK(gs::core::is_nodata(surf->z[k]));
                continue;
            }
            if (d < 0.1) {   // includes the nodes on the hull (d = 0), which plain interpolates
                CHECK(gs::core::is_nodata(surf->z[k]));
                newly_blank += gs::core::is_nodata(plain->z[k]) ? 0u : 1u;
            } else {
                CHECK(surf->z[k] == plain->z[k]);
            }
        }
    }
    CHECK(newly_blank == 4u * 40u);   // the 4 x 40 boundary nodes of [0, 10]^2 at spacing 0.25
    c.hull_margin_cells = -1.0;
    CHECK(!gg::grid_natural_neighbor(pts, g, c, job));
}

TEST_CASE("gs.natural_neighbour surfer_compatible maps to Surfer's hull margin", "[gs][natneigh][surfer]") {
    CHECK(gsadapt::natural_neighbour_config(resolved(ids::kGsNaturalNeighbour, json::object())).hull_margin_cells ==
          0.0);
    CHECK(gsadapt::natural_neighbour_config(resolved(ids::kGsNaturalNeighbour, json{{"surfer_compatible", true}}))
              .hull_margin_cells == gg::kNatNeighSurferHullMargin);
}

// ---- block kriging drift row (V-F8) -------------------------------------------------------------

TEST_CASE("Block kriging drift row is the exact cell average of x^2, xy, y^2 for both rules",
          "[gs][kriging][surfer]") {
    // Universal kriging reproduces its drift: for data on a quadratic q(x, y)
    // the estimate is sum_t beta_t f0_t, i.e. the drift row f0 applied to q.
    // The exact cell average of q over a bx x by block is
    //   q(x0, y0) + a_xx bx^2 / 12 + a_yy by^2 / 12   (xy averages to x0 y0),
    // which the Gauss-Legendre product weights give exactly. With Surfer's
    // covariance table (corners 25/384) the drift row must still use them
    // (Gridding Studio 85a89ca); the table normalised to sum 1 does not.
    const double axx = 0.7, axy = -0.4, ayy = 1.3;
    auto q = [&](double x, double y) { return 2.0 + 0.3 * x - 0.8 * y + axx * x * x + axy * x * y + ayy * y * y; };
    std::vector<gg::PipelinePoint> pts;
    std::mt19937 rng(23);
    std::uniform_real_distribution<double> u(0.0, 10.0);
    for (int k = 0; k < 30; ++k) {
        const double x = u(rng), y = u(rng);
        pts.push_back({x, y, q(x, y)});
    }
    const auto g = geom(6, 5, 1.0, 9.0, 2.0, 8.0);   // dx = 1.6, dy = 1.5
    for (const auto rule : {gg::KrigingBlockRule::GaussLegendre, gg::KrigingBlockRule::Surfer}) {
        gg::KrigingConfig cfg;
        gg::VariogramComponent sph;
        sph.type = gg::VariogramModelType::Spherical;
        sph.scale = 1.0;
        sph.range = 6.0;
        cfg.model.components = {sph};
        cfg.model.nugget_micro = 0.05;
        cfg.drift = gg::KrigingDrift::Quadratic;
        cfg.kind = gg::KrigingKind::Block;
        cfg.block_dx = 1.6;
        cfg.block_dy = 1.5;
        cfg.block_rule = rule;
        auto r = gg::grid_kriging(pts, g, cfg);
        REQUIRE(r);
        for (std::uint64_t row = 0; row < g.rows; ++row) {
            for (std::uint64_t col = 0; col < g.cols; ++col) {
                const double x0 = g.x_at(col), y0 = g.y_at(row);
                const double cell_avg = q(x0, y0) + axx * 1.6 * 1.6 / 12.0 + ayy * 1.5 * 1.5 / 12.0;
                INFO("rule " << static_cast<int>(rule) << " node (" << row << ", " << col << ")");
                CHECK(r->z[row * g.cols + col] == Approx(cell_avg).margin(1e-8));
            }
        }
    }
}

// ---- Surfer search boundary, (x, y) tie-break, local polynomial, Shepard ------------------------
// (Gridding Studio ebaaf2b / e88128d / 8bc83fb; surfer-compare REPORT "Options added")

namespace {
// value of the grid node nearest to (x, y)
double node_at(const gs::core::Grid2D& g, double x, double y) {
    const auto c = static_cast<std::uint64_t>(std::llround((x - g.geom.xmin) / g.geom.dx()));
    const auto r = static_cast<std::uint64_t>(std::llround((y - g.geom.ymin) / g.geom.dy()));
    return g.z[r * g.geom.cols + c];
}
}  // namespace

TEST_CASE("Surfer search boundary: a datum exactly on the radius (single-precision 1 / R)", "[gs][search][surfer]") {
    // node (0, 0); data at distance 0 and exactly R. Surfer keeps a datum when
    // (d * float(1 / R))^2 <= 1: excluded for R = 20 (float(1/20) > 1/20),
    // included for R = 4 (1/4 exact). Gridding Studio includes it (d <= R).
    for (const double R : {20.0, 4.0}) {
        const std::vector<gg::PipelinePoint> pts{{0.0, 0.0, 1.0}, {R, 0.0, 101.0}};
        const auto g = geom(3, 3, -1.0, 1.0, -1.0, 1.0);
        const bool surfer_excludes = R == 20.0;
        gs::core::JobContext job;
        gg::MovingAverageConfig ma;
        ma.search_radius = R;
        auto a = gg::grid_moving_average(pts, g, ma, job);
        ma.surfer_search_boundary = true;
        auto b = gg::grid_moving_average(pts, g, ma, job);
        REQUIRE(a);
        REQUIRE(b);
        CHECK(node_at(*a, 0.0, 0.0) == Approx(51.0));
        CHECK(node_at(*b, 0.0, 0.0) == Approx(surfer_excludes ? 1.0 : 51.0));

        gg::IdwConfig idw;
        idw.search_radius = R;
        idw.smooth = 1.0;   // not exact at the datum, so the far datum's weight shows
        auto ia = gg::grid_idw(pts, g, idw, job);
        idw.surfer_search_boundary = true;
        auto ib = gg::grid_idw(pts, g, idw, job);
        REQUIRE(ia);
        REQUIRE(ib);
        CHECK(node_at(*ia, 0.0, 0.0) > 1.0 + 1e-6);
        if (surfer_excludes) CHECK(node_at(*ib, 0.0, 0.0) == Approx(1.0));
        else CHECK(node_at(*ib, 0.0, 0.0) == node_at(*ia, 0.0, 0.0));
    }
}

TEST_CASE("Surfer (x, y) tie-break of equally distant data", "[gs][search][surfer]") {
    // node (0, 0), two data at distance 10: input order prefers the first
    // (x = 10); Surfer the smaller x (x = -10).
    const std::vector<gg::PipelinePoint> pts{{10.0, 0.0, 7.0}, {-10.0, 0.0, 3.0}, {0.0, 30.0, 0.0}};
    const auto g = geom(3, 3, -1.0, 1.0, -1.0, 1.0);
    gs::core::JobContext job;
    gg::NearestNeighborConfig nn;
    auto a = gg::grid_nearest_neighbor(pts, g, nn, job);
    nn.xy_tie_break = true;
    auto b = gg::grid_nearest_neighbor(pts, g, nn, job);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(node_at(*a, 0.0, 0.0) == 7.0);
    CHECK(node_at(*b, 0.0, 0.0) == 3.0);

    gg::IdwConfig idw;
    idw.max_neighbors = 1;
    auto ia = gg::grid_idw(pts, g, idw, job);
    idw.xy_tie_break = true;
    auto ib = gg::grid_idw(pts, g, idw, job);
    REQUIRE(ia);
    REQUIRE(ib);
    CHECK(node_at(*ia, 0.0, 0.0) == Approx(7.0));
    CHECK(node_at(*ib, 0.0, 0.0) == Approx(3.0));
}

TEST_CASE("Local polynomial surfer_compatible: weight (1 - d/R)^(2p), requested order only", "[gs][locpoly][surfer]") {
    // order 1 at node (0, 0): the weighted least-squares plane through the data
    // within R, value = its intercept. Surfer's weight is the square of
    // Gridding Studio's.
    std::vector<gg::PipelinePoint> pts{{1.0, 2.0, 3.0}, {-3.0, 1.0, -1.0}, {2.5, -2.0, 4.0},
                                       {-1.0, -3.5, 0.5}, {4.0, 4.0, 6.0}, {-5.0, 3.0, 2.0}};
    const double R = 10.0, p = 2.0;
    auto wls = [&](double expo) {
        double A[3][4] = {};
        for (const auto& q : pts) {
            const double w = std::pow(1.0 - std::hypot(q.x, q.y) / R, expo);
            const double f[3] = {1.0, q.x, q.y};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) A[r][c] += w * f[r] * f[c];
                A[r][3] += w * f[r] * q.z;
            }
        }
        for (int k = 0; k < 3; ++k)   // Gauss-Jordan (SPD, no pivoting needed)
            for (int r = 0; r < 3; ++r) {
                if (r == k) continue;
                const double m = A[r][k] / A[k][k];
                for (int c = 0; c < 4; ++c) A[r][c] -= m * A[k][c];
            }
        return A[0][3] / A[0][0];
    };
    const auto g = geom(3, 3, -1.0, 1.0, -1.0, 1.0);
    gs::core::JobContext job;
    gg::LocalPolynomialConfig c;
    c.order = 1;
    c.search_radius = R;
    c.weight_power = p;
    auto a = gg::grid_local_polynomial(pts, g, c, job);
    c.surfer_compatible = true;
    auto b = gg::grid_local_polynomial(pts, g, c, job);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(node_at(*a, 0.0, 0.0) == Approx(wls(p)).margin(1e-10));
    CHECK(node_at(*b, 0.0, 0.0) == Approx(wls(2.0 * p)).margin(1e-10));
    CHECK(std::abs(wls(p) - wls(2.0 * p)) > 1e-3);

    // order 2 needs 6 data: with 4 in the ellipse Gridding Studio falls back
    // to a lower order, Surfer leaves the node blank
    pts.resize(4);
    c.order = 2;
    c.surfer_compatible = false;
    auto lo = gg::grid_local_polynomial(pts, g, c, job);
    c.surfer_compatible = true;
    auto blank = gg::grid_local_polynomial(pts, g, c, job);
    REQUIRE(lo);
    REQUIRE(blank);
    CHECK(std::isfinite(node_at(*lo, 0.0, 0.0)));
    CHECK(gs::core::is_nodata(node_at(*blank, 0.0, 0.0)));
}

TEST_CASE("Shepard Surfer Rq: a different surface, still exact at the data", "[gs][shepard][surfer]") {
    const auto pts = scattered(40, 31, wavy);
    std::vector<gg::PipelinePoint> on_nodes;   // data moved onto nodes of a 5-spacing grid
    for (const auto& q : pts) {
        const double x = 5.0 * std::round(q.x / 5.0), y = 5.0 * std::round(q.y / 5.0);
        bool dup = false;
        for (const auto& o : on_nodes) dup = dup || (o.x == x && o.y == y);
        if (!dup) on_nodes.push_back({x, y, wavy(x, y)});
    }
    const auto g = geom(21, 21, 0.0, 100.0, 0.0, 100.0);
    gs::core::JobContext job;
    gg::ShepardConfig c;
    auto a = gg::grid_modified_shepard(on_nodes, g, c, job);
    c.rq_mode = gg::ShepardRqMode::Surfer;
    auto b = gg::grid_modified_shepard(on_nodes, g, c, job);
    REQUIRE(a);
    REQUIRE(b);
    double worst = 0.0;
    for (std::size_t k = 0; k < a->z.size(); ++k) worst = std::max(worst, std::abs(a->z[k] - b->z[k]));
    CHECK(worst > 1e-3);
    for (const auto& q : on_nodes) {
        CHECK(node_at(*a, q.x, q.y) == Approx(q.z).margin(1e-9));
        CHECK(node_at(*b, q.x, q.y) == Approx(q.z).margin(1e-9));
    }
}

TEST_CASE("gs.* surfer_compatible options map to the Surfer settings, default off", "[gs][surfer]") {
    const json on{{"surfer_compatible", true}};
    const auto idw0 = gsadapt::idw_config(resolved(ids::kGsIdw, json::object()));
    const auto idw1 = gsadapt::idw_config(resolved(ids::kGsIdw, on));
    CHECK_FALSE(idw0.surfer_search_boundary);
    CHECK_FALSE(idw0.xy_tie_break);
    CHECK(idw1.surfer_search_boundary);
    CHECK(idw1.xy_tie_break);
    CHECK(idw1.fault_mode == gg::IdwFaultMode::Exclude);   // faults are not exposed
    const auto nn0 = gsadapt::nearest_neighbour_config(resolved(ids::kGsNearestNeighbour, json::object()));
    const auto nn1 = gsadapt::nearest_neighbour_config(resolved(ids::kGsNearestNeighbour, on));
    CHECK_FALSE(nn0.surfer_search_boundary);
    CHECK_FALSE(nn0.xy_tie_break);
    CHECK(nn1.surfer_search_boundary);
    CHECK(nn1.xy_tie_break);
    CHECK_FALSE(gsadapt::moving_average_config(resolved(ids::kGsMovingAverage, json::object())).surfer_search_boundary);
    CHECK(gsadapt::moving_average_config(resolved(ids::kGsMovingAverage, on)).surfer_search_boundary);
    const auto lp0 = gsadapt::local_polynomial_config(resolved(ids::kGsLocalPolynomial, json::object()));
    const auto lp1 = gsadapt::local_polynomial_config(resolved(ids::kGsLocalPolynomial, on));
    CHECK_FALSE(lp0.surfer_compatible);
    CHECK_FALSE(lp0.surfer_search_boundary);
    CHECK(lp1.surfer_compatible);
    CHECK(lp1.surfer_search_boundary);
    CHECK(gsadapt::shepard_config(resolved(ids::kGsShepard, json::object())).rq_mode == gg::ShepardRqMode::Renka);
    CHECK(gsadapt::shepard_config(resolved(ids::kGsShepard, on)).rq_mode == gg::ShepardRqMode::Surfer);
}
