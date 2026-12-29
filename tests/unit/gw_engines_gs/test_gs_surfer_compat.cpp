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

// ---- natural neighbour (V-F9) -------------------------------------------------------------------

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
