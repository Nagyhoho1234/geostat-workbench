// Unit tests of gw_estim (WS7b): the cached covariance evaluator, the
// neighbourhood search, native.krige3d (analytical properties of plan §9.8,
// drift reproduction, conventions, threading, cancellation, errors) and
// equality with the gs.kriging2d adapter for 2D cases where both apply.
#include "gw/estim/covariance.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/estim/search.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>
#include <random>

using Catch::Approx;
using namespace gw;
using namespace gw::engines;

namespace {

Dataset make_dataset(std::size_t n, std::uint32_t seed, bool three_d, double zext = 40.0) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 100.0), uz(0.0, zext), e(-0.05, 0.05);
    Dataset d;
    d.name = "synthetic";
    Column x{"x", {}}, y{"y", {}}, z{"z", {}}, v{"v", {}}, s{"s", {}};
    for (std::size_t i = 0; i < n; ++i) {
        const double xi = u(rng), yi = u(rng), zi = three_d ? uz(rng) : 0.0;
        x.values.push_back(xi);
        y.values.push_back(yi);
        z.values.push_back(zi);
        v.values.push_back(std::sin(xi / 15.0) + 0.5 * std::cos(yi / 9.0) + 0.02 * zi + e(rng));
        s.values.push_back(std::cos(xi / 20.0) + 0.3 * yi / 100.0);
    }
    if (three_d) {
        d.columns = {x, y, z, v, s};
        d.roles[ColumnRole::X] = {0};
        d.roles[ColumnRole::Y] = {1};
        d.roles[ColumnRole::Z] = {2};
        d.roles[ColumnRole::Variable] = {3, 4};
    } else {
        d.columns = {x, y, v, s};
        d.roles[ColumnRole::X] = {0};
        d.roles[ColumnRole::Y] = {1};
        d.roles[ColumnRole::Variable] = {2, 3};
    }
    return d;
}

VariogramModel sph_model(double nugget_micro = 0.1, double nugget_error = 0.0) {
    VariogramModel m;
    m.nugget_micro = nugget_micro;
    m.nugget_error = nugget_error;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1.0;
    s.length = 40.0;
    m.structures.push_back(s);
    return m;
}

VariogramModel rotated_model() {
    VariogramModel m;
    m.nugget_micro = 0.05;
    Structure a;
    a.type = StructureType::Spherical;
    a.sill = 0.6;
    a.length = 50.0;
    a.aniso = {30.0, 20.0, 10.0, 0.5, 0.2};
    Structure b;
    b.type = StructureType::Exponential;
    b.sill = 0.4;
    b.length = 25.0;
    b.aniso = {30.0, 20.0, 10.0, 0.5, 0.25};
    m.structures = {a, b};
    return m;
}

GridDef grid2d(std::int64_t n = 21) {
    GridDef g;
    g.nx = g.ny = n;
    g.xmn = g.ymn = 0.0;
    g.xsiz = g.ysiz = 100.0 / static_cast<double>(n - 1);
    return g;
}

GridDef grid3d() {
    GridDef g;
    g.nx = 16;
    g.ny = 14;
    g.nz = 6;
    g.xmn = 3.0;
    g.ymn = 4.0;
    g.zmn = 2.0;
    g.xsiz = 6.0;
    g.ysiz = 7.0;
    g.zsiz = 6.5;
    return g;
}

KrigeParams ok_params(const std::string& var = "v") {
    KrigeParams p;
    p.type = KrigeParams::Type::Ordinary;
    p.variable = var;
    p.search.max_data = 16;
    p.search.min_data = 3;
    return p;
}

ServiceRegistry& registry() {
    static ServiceRegistry r;
    static const bool once = [] {
        register_gs_services(r);
        estim::register_estim_services(r);
        return true;
    }();
    (void)once;
    return r;
}

bool bitwise_equal(const std::vector<double>& a, const std::vector<double>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0;
}

}  // namespace

// ---- covariance evaluator ----------------------------------------------------------------

TEST_CASE("CovarianceModel::gamma is bit-identical to VariogramModel::gamma", "[gw_estim]") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> u(-80.0, 80.0), ang(-180.0, 360.0), an(0.1, 2.0), len(1.0, 60.0);
    for (int t = 0; t < kStructureTypeCount; ++t) {
        VariogramModel m;
        m.nugget_micro = 0.2;
        m.nugget_error = 0.1;
        Structure s;
        s.type = static_cast<StructureType>(t);
        s.sill = 1.3;
        s.length = len(rng);
        s.power = 1.2;
        s.aniso = {ang(rng), ang(rng) / 4.0, ang(rng) / 4.0, an(rng), an(rng)};
        m.structures = {s, s};
        m.structures[1].aniso.azimuth += 40.0;
        auto c = estim::CovarianceModel::create(m, 100.0);
        REQUIRE(c);
        for (int k = 0; k < 200; ++k) {
            const double dx = u(rng), dy = u(rng), dz = u(rng) / 4.0;
            REQUIRE(c->gamma(dx, dy, dz) == m.gamma(dx, dy, dz));
        }
        CHECK(c->gamma(0, 0, 0) == 0.0);
        CHECK(c->bounded() == m.bounded());
        if (m.bounded()) CHECK(c->c0() == m.total_sill());
        else CHECK(c->c0() > 0.0);
    }
}

// ---- search --------------------------------------------------------------------------------

TEST_CASE("NeighborSearch: binned search equals a brute-force scan; octants and exclusion", "[gw_estim]") {
    const Dataset d = make_dataset(800, 3, true);
    const auto& x = d.columns[0].values;
    const auto& y = d.columns[1].values;
    const auto& z = d.columns[2].values;
    SearchParams p;
    p.radii = {35.0, 20.0, 8.0};
    p.angles = {30.0, 20.0, 10.0};
    p.max_data = 24;
    auto s = estim::NeighborSearch::create(x, y, z, p);
    REQUIRE(s);
    estim::NeighborSearch::Scratch sc;
    std::vector<estim::Neighbor> nb;
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> u(-10.0, 110.0), uz(-5.0, 45.0);
    for (int q = 0; q < 300; ++q) {
        const double x0 = u(rng), y0 = u(rng), z0 = uz(rng);
        s->find(x0, y0, z0, nb, sc);
        std::vector<estim::Neighbor> ref;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double h = s->sqdist(x[i] - x0, y[i] - y0, z[i] - z0);
            if (h <= 35.0 * 35.0) ref.push_back({i, h});
        }
        std::sort(ref.begin(), ref.end(), [](auto& a, auto& b) {
            return a.sqdist < b.sqdist || (a.sqdist == b.sqdist && a.index < b.index);
        });
        if (ref.size() > 24) ref.resize(24);
        REQUIRE(nb.size() == ref.size());
        for (std::size_t k = 0; k < nb.size(); ++k) REQUIRE(nb[k].index == ref[k].index);
    }
    // Octants: at most max_per_octant per octant.
    p.max_per_octant = 2;
    auto so = estim::NeighborSearch::create(x, y, z, p);
    REQUIRE(so);
    so->find(50.0, 50.0, 20.0, nb, sc);
    int count[8] = {};
    for (const auto& n : nb) {
        const double dx = x[n.index] - 50.0, dy = y[n.index] - 50.0, dz = z[n.index] - 20.0;
        int q = dz < 0 ? 4 : 0;
        q += (dx <= 0 && dy > 0) ? 0 : (dx > 0 && dy >= 0) ? 1 : (dx < 0 && dy <= 0) ? 2 : 3;
        ++count[q];
    }
    for (int c : count) CHECK(c <= 2);
    CHECK(nb.size() <= 16);
    // Exclusion of a coincident datum.
    s->find(x[5], y[5], z[5], nb, sc, 1e-9);
    for (const auto& n : nb) CHECK(n.index != 5);
}

// ---- kriging: analytical properties -----------------------------------------------------------

TEST_CASE("krige3d reproduces data at data locations (micro nugget) and smooths with an error nugget",
          "[gw_estim]") {
    Dataset d;
    d.columns = {{"x", {10.0, 30.0, 50.0, 70.0, 30.0}}, {"y", {10.0, 50.0, 20.0, 60.0, 80.0}},
                 {"v", {1.0, 2.0, 3.0, 2.5, 0.5}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    GridDef g;
    g.nx = 4;
    g.ny = 1;
    g.xmn = 10.0;
    g.ymn = 10.0;
    g.xsiz = 20.0;   // nodes (10,10) coincides with datum 0
    KrigeParams p = ok_params();
    p.search.min_data = 1;
    JobContext ctx;
    auto r = estim::krige3d(d, sph_model(0.3, 0.0), p, g, ctx);
    REQUIRE(r);
    CHECK(r->bands[0][0] == Approx(1.0).margin(1e-10));
    CHECK(r->bands[1][0] == Approx(0.0).margin(1e-10));
    // Error nugget: smooths; the reported variance adds the error nugget (Surfer convention).
    auto e = estim::krige3d(d, sph_model(0.0, 0.3), p, g, ctx);
    REQUIRE(e);
    CHECK(std::abs(e->bands[0][0] - 1.0) > 1e-3);
    p.variance_includes_error_nugget = false;
    auto f = estim::krige3d(d, sph_model(0.0, 0.3), p, g, ctx);
    REQUIRE(f);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(e->bands[0][i] == f->bands[0][i]);
        CHECK(e->bands[1][i] == Approx(f->bands[1][i] + 0.3).epsilon(1e-12));
    }
    // Away from the data, micro and error nugget give the same estimate (Cressie).
    auto m = estim::krige3d(d, sph_model(0.3, 0.0), p, g, ctx);
    REQUIRE(m);
    for (std::size_t i = 1; i < 4; ++i) CHECK(m->bands[0][i] == Approx(f->bands[0][i]).epsilon(1e-10));
    // Standard deviation band.
    p.report_stddev = true;
    p.variance_includes_error_nugget = true;
    auto s = estim::krige3d(d, sph_model(0.0, 0.3), p, g, ctx);
    REQUIRE(s);
    CHECK(s->band_names[1] == "stddev");
    CHECK(s->bands[1][2] == Approx(std::sqrt(e->bands[1][2])).epsilon(1e-12));
}

TEST_CASE("krige3d: symmetric configurations give symmetric weights", "[gw_estim]") {
    Dataset d;
    d.columns = {{"x", {-1.0, 1.0, 0.0, 0.0, 0.0, 0.0}}, {"y", {0.0, 0.0, -1.0, 1.0, 0.0, 0.0}},
                 {"z", {0.0, 0.0, 0.0, 0.0, -1.0, 1.0}}, {"v", {1.0, 2.0, 3.0, 4.0, 5.0, 6.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Z] = {2};
    GridDef g;   // one node at the origin
    g.xmn = g.ymn = g.zmn = 0.0;
    VariogramModel m = sph_model(0.0);
    m.structures[0].length = 5.0;
    JobContext ctx;
    auto r = estim::krige3d(d, m, ok_params(), g, ctx);
    REQUIRE(r);
    CHECK(r->bands[0][0] == Approx(3.5).epsilon(1e-12));
}

TEST_CASE("krige3d: rotating data, model and search together leaves the estimates unchanged", "[gw_estim]") {
    const Dataset d = make_dataset(300, 5, true);
    KrigeParams p = ok_params();
    p.search.radii = {60.0, 35.0, 15.0};
    p.search.angles = {30.0, 20.0, 10.0};
    p.search.max_data = 20;
    VariogramModel m = rotated_model();
    JobContext ctx;
    auto a = estim::krige3d_cross_validate(d, m, p, ctx);
    REQUIRE(a);
    const double phi = 37.0, c = std::cos(phi * std::numbers::pi / 180.0), s = std::sin(phi * std::numbers::pi / 180.0);
    Dataset r = d;   // clockwise rotation by phi about z: north -> azimuth phi
    for (std::size_t i = 0; i < d.row_count(); ++i) {
        const double x = d.columns[0].values[i], y = d.columns[1].values[i];
        r.columns[0].values[i] = x * c + y * s;
        r.columns[1].values[i] = -x * s + y * c;
    }
    VariogramModel mr = m;
    for (auto& st : mr.structures) st.aniso.azimuth += phi;
    KrigeParams pr = p;
    pr.search.angles[0] += phi;
    auto b = estim::krige3d_cross_validate(r, mr, pr, ctx);
    REQUIRE(b);
    REQUIRE(a->estimate.size() == b->estimate.size());
    for (std::size_t i = 0; i < a->estimate.size(); ++i) {
        CHECK(b->estimate[i] == Approx(a->estimate[i]).margin(1e-9));
        CHECK(b->variance[i] == Approx(a->variance[i]).margin(1e-9));
    }
}

TEST_CASE("krige3d: universal kriging reproduces linear and quadratic trends exactly", "[gw_estim]") {
    Dataset d = make_dataset(200, 9, true);
    auto& v = d.columns[3].values;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const double x = d.columns[0].values[i], y = d.columns[1].values[i], z = d.columns[2].values[i];
        v[i] = 2.0 + 0.05 * x - 0.03 * y + 0.02 * z + 1e-3 * x * x - 2e-3 * x * y + 5e-4 * z * z;
    }
    KrigeParams p = ok_params();
    p.type = KrigeParams::Type::UniversalDrift;
    p.drift_terms = {true, true, true, true, true, true, true, true, true};
    p.search.max_data = 40;
    p.search.min_data = 12;
    const GridDef g = grid3d();
    JobContext ctx;
    auto r = estim::krige3d(d, rotated_model(), p, g, ctx);
    REQUIRE(r);
    std::size_t n = 0;
    for (std::int64_t i = 0; i < g.cell_count(); ++i) {
        const double e = r->bands[0][static_cast<std::size_t>(i)];
        if (std::isnan(e)) continue;
        const double x = g.xmn + double(i % g.nx) * g.xsiz, y = g.ymn + double((i / g.nx) % g.ny) * g.ysiz,
                     z = g.zmn + double(i / (g.nx * g.ny)) * g.zsiz;
        const double t = 2.0 + 0.05 * x - 0.03 * y + 0.02 * z + 1e-3 * x * x - 2e-3 * x * y + 5e-4 * z * z;
        REQUIRE(e == Approx(t).margin(1e-7));
        ++n;
    }
    CHECK(n > static_cast<std::size_t>(g.cell_count()) / 2);
}

TEST_CASE("krige3d: external drift and non-stationary simple kriging", "[gw_estim]") {
    Dataset d = make_dataset(150, 13, false);
    const GridDef g = grid2d(11);
    auto dg = std::make_shared<Grid>();
    dg->def = g;
    dg->band_names = {"drift"};
    std::vector<double> band(static_cast<std::size_t>(g.cell_count()));
    const auto drift = [](double x, double y) { return std::cos(x / 20.0) + 0.3 * y / 100.0; };
    for (std::int64_t i = 0; i < g.cell_count(); ++i)
        band[static_cast<std::size_t>(i)] = drift(g.xmn + double(i % g.nx) * g.xsiz, g.ymn + double(i / g.nx) * g.ysiz);
    dg->bands = {band};
    // v = 3 + 2·s exactly: KED reproduces it at every node.
    auto& v = d.columns[2].values;
    const auto& s = d.columns[3].values;
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = 3.0 + 2.0 * s[i];
    KrigeParams p = ok_params();
    p.type = KrigeParams::Type::ExternalDrift;
    p.external_drift_variable = "s";
    p.drift_grid = dg;
    JobContext ctx;
    auto r = estim::krige3d(d, sph_model(), p, g, ctx);
    REQUIRE(r);
    for (std::size_t i = 0; i < band.size(); ++i) CHECK(r->bands[0][i] == Approx(3.0 + 2.0 * band[i]).margin(1e-8));
    auto cv = estim::krige3d_cross_validate(d, sph_model(), p, ctx);
    REQUIRE(cv);
    for (std::size_t i = 0; i < cv->estimate.size(); ++i)
        CHECK(cv->estimate[i] == Approx(cv->true_value[i]).margin(1e-8));
    // NSSK with v = local mean exactly: residuals are zero, estimate = local mean.
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = s[i];
    p.type = KrigeParams::Type::NonStationarySimple;
    auto n = estim::krige3d(d, sph_model(), p, g, ctx);
    REQUIRE(n);
    for (std::size_t i = 0; i < band.size(); ++i) CHECK(n->bands[0][i] == Approx(band[i]).margin(1e-10));
    // Without a drift grid the grid run is refused.
    p.drift_grid.reset();
    auto bad = estim::krige3d(d, sph_model(), p, g, ctx);
    REQUIRE(!bad);
    CHECK(detail_code(bad.error()) == estim::kMissingDrift);
}

TEST_CASE("krige3d: block kriging", "[gw_estim]") {
    const Dataset d = make_dataset(300, 17, true);
    const GridDef g = grid3d();
    KrigeParams p = ok_params();
    JobContext ctx;
    auto pt = estim::krige3d(d, rotated_model(), p, g, ctx);
    p.block_discretization = {1, 1, 1};
    REQUIRE(pt);
    p.block_discretization = {3, 3, 3};
    std::vector<std::string> notes;
    VariogramModel me = rotated_model();
    me.nugget_error = 0.1;
    auto bl = estim::krige3d(d, me, p, g, ctx, {}, &notes);
    REQUIRE(bl);
    // Block variance is smaller than point variance; a note documents the error nugget convention.
    std::size_t smaller = 0, finite = 0;
    for (std::size_t i = 0; i < pt->bands[1].size(); ++i) {
        if (std::isnan(pt->bands[1][i])) continue;
        ++finite;
        if (bl->bands[1][i] < pt->bands[1][i]) ++smaller;
    }
    CHECK(smaller == finite);
    REQUIRE(!notes.empty());
    CHECK(notes.front().find("block kriging") != std::string::npos);
}

TEST_CASE("krige3d: results are identical for 1 and N threads and any chunk size", "[gw_estim]") {
    const Dataset d = make_dataset(600, 19, true);
    const GridDef g = grid3d();
    KrigeParams p = ok_params();
    p.search.radii = {60.0, 35.0, 15.0};
    p.search.angles = {30.0, 20.0, 10.0};
    p.search.max_per_octant = 3;
    p.search.max_data = 24;
    JobContext one(1), many(8);
    auto a = estim::krige3d(d, rotated_model(), p, g, one);
    estim::Krige3DOptions o;
    o.chunk_size = 7;
    auto b = estim::krige3d(d, rotated_model(), p, g, many, o);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(bitwise_equal(a->bands[0], b->bands[0]));
    CHECK(bitwise_equal(a->bands[1], b->bands[1]));
    auto ca = estim::krige3d_cross_validate(d, rotated_model(), p, one);
    auto cb = estim::krige3d_cross_validate(d, rotated_model(), p, many, o);
    REQUIRE(ca);
    REQUIRE(cb);
    CHECK(bitwise_equal(ca->estimate, cb->estimate));
    CHECK(bitwise_equal(ca->variance, cb->variance));
}

TEST_CASE("krige3d: cancellation and progress", "[gw_estim]") {
    const Dataset d = make_dataset(300, 23, true);
    const GridDef g = grid3d();
    JobContext ctx(4);
    std::atomic<int> calls{0};
    double last = 0.0;
    ctx.set_progress_callback([&](double f, std::string_view) {
        ++calls;
        last = f;
    });
    auto r = estim::krige3d(d, rotated_model(), ok_params(), g, ctx);
    REQUIRE(r);
    CHECK(calls > 1);
    CHECK(last == 1.0);
    JobContext cancel(4);
    cancel.request_cancel();
    auto c = estim::krige3d(d, rotated_model(), ok_params(), g, cancel);
    REQUIRE(!c);
    CHECK(c.error().code == ErrorCode::Cancelled);
    // Cancel from the progress callback mid-run.
    JobContext mid(2);
    mid.set_progress_callback([&](double f, std::string_view) {
        if (f > 0.1) mid.request_cancel();
    });
    estim::Krige3DOptions o;
    o.chunk_size = 16;
    auto m = estim::krige3d(d, rotated_model(), ok_params(), g, mid, o);
    REQUIRE(!m);
    CHECK(m.error().code == ErrorCode::Cancelled);
}

TEST_CASE("krige3d: errors and unestimated nodes", "[gw_estim]") {
    const Dataset d = make_dataset(50, 29, false);
    JobContext ctx;
    KrigeParams p = ok_params("nope");
    auto a = estim::krige3d(d, sph_model(), p, grid2d(), ctx);
    REQUIRE(!a);
    CHECK(detail_code(a.error()) == estim::kMissingColumn);
    VariogramModel lin;
    Structure s;
    s.type = StructureType::Linear;
    s.sill = 1.0;
    s.length = 10.0;
    lin.structures = {s};
    p = ok_params();
    p.type = KrigeParams::Type::Simple;
    auto b = estim::krige3d(d, lin, p, grid2d(), ctx);
    REQUIRE(!b);
    CHECK(detail_code(b.error()) == estim::kUnboundedSimple);
    // OK with an unbounded (linear) model works.
    p.type = KrigeParams::Type::Ordinary;
    auto c = estim::krige3d(d, lin, p, grid2d(), ctx);
    REQUIRE(c);
    // Too few data within a small radius: NaN.
    p.search.radii = {2.0, 2.0, 2.0};
    p.search.min_data = 3;
    auto e = estim::krige3d(d, sph_model(), p, grid2d(), ctx);
    REQUIRE(e);
    std::size_t nan = 0;
    for (double v : e->bands[0]) nan += std::isnan(v) ? 1u : 0u;
    CHECK(nan > 0);
}

TEST_CASE("native.krige3d is registered and runs through the registry", "[gw_estim]") {
    auto est = registry().create<IEstimator>(ids::kKrige3D);
    REQUIRE(est != nullptr);
    CHECK(est->id() == ids::kKrige3D);
    const Dataset d = make_dataset(80, 31, false);
    JobContext ctx;
    auto r = est->run(d, sph_model(), ok_params(), grid2d(), ctx);
    REQUIRE(r);
    CHECK(r->band_names == std::vector<std::string>{"estimate", "variance"});
    auto cv = est->cross_validate(d, sph_model(), ok_params(), ctx);
    REQUIRE(cv);
    CHECK(cv->rows.size() == 80);
    CHECK(cv->correlation > 0.5);
}

// ---- equality with gs.kriging2d (plan §3.5 "Kriging equivalence", §9.8) ----------------------
// Point kriging in 2D with neighbourhoods both engines define the same way:
// global (max_data >= n) or k nearest (isotropic radius, no octants), on data
// without distance ties. Intentional differences (not compared): block kriging
// (GS: 3x3 Gauss-Legendre over the cell; native: kt3d nxdis x nydis points,
// nuggets excluded from block covariances), octants (GS: 8 angular sectors;
// native: GSLIB octants), anisotropic search ellipses (GS orders by Euclidean
// distance, native by the anisotropic search distance) and drift-term choices
// GS does not offer (z terms, partial quadratic sets).
TEST_CASE("krige3d equals gs.kriging2d for 2D point kriging", "[gw_estim][gs]") {
    auto gs = registry().create<IEstimator>(ids::kGsKriging);
    auto nat = registry().create<IEstimator>(ids::kKrige3D);
    REQUIRE(gs != nullptr);
    REQUIRE(nat != nullptr);
    const Dataset d = make_dataset(120, 37, false);
    const GridDef g = grid2d(15);

    struct Variant {
        const char* name;
        KrigeParams p;
        VariogramModel m;
    };
    std::vector<Variant> variants;
    KrigeParams global = ok_params();
    global.search.max_data = 1000;
    global.search.min_data = 1;
    VariogramModel aniso;
    aniso.nugget_micro = 0.05;
    Structure ex;
    ex.type = StructureType::Exponential;
    ex.sill = 1.0;
    ex.length = 15.0;
    ex.aniso = {30.0, 0.0, 0.0, 0.4, 1.0};
    aniso.structures = {ex};
    aniso.vertical_defined = false;
    variants.push_back({"OK global, spherical", global, sph_model()});
    variants.push_back({"OK global, anisotropic exponential", global, aniso});
    {
        KrigeParams p = global;
        p.type = KrigeParams::Type::Simple;
        p.simple_mean = 0.3;
        variants.push_back({"SK global", p, sph_model()});
    }
    {
        KrigeParams p = global;
        p.type = KrigeParams::Type::UniversalDrift;
        p.drift_terms = {true, true, false, false, false, false, false, false, false};
        variants.push_back({"UK linear", p, aniso});
        p.drift_terms = {true, true, false, true, true, false, true, false, false};
        variants.push_back({"UK quadratic", p, sph_model()});
    }
    variants.push_back({"OK global, error nugget", global, sph_model(0.05, 0.2)});
    {
        KrigeParams p = global;
        p.variance_includes_error_nugget = false;
        variants.push_back({"OK global, error nugget, noise-free variance", p, sph_model(0.05, 0.2)});
    }
    {
        KrigeParams p = ok_params();
        p.search.max_data = 12;
        p.search.min_data = 4;
        variants.push_back({"OK 12 nearest", p, aniso});
        p.search.radii = {30.0, 30.0, 30.0};
        variants.push_back({"OK 12 nearest within 30", p, sph_model()});
    }

    for (const auto& v : variants) {
        INFO(v.name);
        JobContext c1, c2;
        auto a = gs->run(d, v.m, v.p, g, c1);
        auto b = nat->run(d, v.m, v.p, g, c2);
        REQUIRE(a);
        REQUIRE(b);
        REQUIRE(a->bands.size() == b->bands.size());
        for (std::size_t k = 0; k < a->bands.size(); ++k)
            for (std::size_t i = 0; i < a->bands[k].size(); ++i) {
                const double x = a->bands[k][i], y = b->bands[k][i];
                if (std::isnan(x) || std::isnan(y)) {
                    REQUIRE(std::isnan(x) == std::isnan(y));
                    continue;
                }
                REQUIRE(y == Approx(x).margin(1e-10 * std::max(1.0, std::abs(x))));
            }
        // Cross-validation (leave-one-out) agrees as well.
        auto ca = gs->cross_validate(d, v.m, v.p, c1);
        auto cb = nat->cross_validate(d, v.m, v.p, c2);
        REQUIRE(ca);
        REQUIRE(cb);
        REQUIRE(ca->estimate.size() == cb->estimate.size());
        for (std::size_t i = 0; i < ca->estimate.size(); ++i) {
            if (std::isnan(ca->estimate[i]) || std::isnan(cb->estimate[i])) {
                REQUIRE(std::isnan(ca->estimate[i]) == std::isnan(cb->estimate[i]));
                continue;
            }
            REQUIRE(cb->estimate[i] == Approx(ca->estimate[i]).margin(1e-10));
            REQUIRE(cb->variance[i] == Approx(ca->variance[i]).margin(1e-10));
        }
    }
}
