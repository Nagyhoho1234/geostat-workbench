// Regression tests of the Neon review fix round n2 (docs/review/neon-verdicts.md),
// gw_estim part: native search, krige3d and simulation. Every numerical case is
// checked against an analytic value or a brute-force reference.
#include "gw/estim/krige3d.hpp"
#include "gw/estim/search.hpp"
#include "gw/estim/sim.hpp"
#include "sim_common.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / "gw_unit_neon_n2";
    fs::create_directories(dir);
    return dir / (name + ".gwgrid");
}

VariogramModel sph(double micro, double error, double sill, double a) {
    VariogramModel m;
    m.nugget_micro = micro;
    m.nugget_error = error;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = a;
    m.structures = {s};
    return m;
}

Dataset points(std::vector<double> x, std::vector<double> y, std::vector<double> v) {
    Dataset d;
    d.columns = {Column{"x", std::move(x)}, Column{"y", std::move(y)}, Column{"v", std::move(v)}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

std::vector<float> all_values(const GridStack& s) {
    std::vector<float> out;
    for (std::int64_t r = 0; r < s.realizations(); ++r) {
        auto v = s.read(r);
        REQUIRE(v);
        out.insert(out.end(), v->begin(), v->end());
    }
    return out;
}

}  // namespace

TEST_CASE("N-1: sgsim multigrid with an empty coarse level does not crash", "[neon][n2][sim]") {
    // 5x5 grid, 3 levels: the only level-2 node (0,0) holds the datum, so the first level is empty.
    const Dataset d = points({0.0}, {0.0}, {1.0});
    const VariogramModel m = sph(0.0, 0.0, 1.0, 3.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    SimParams p;
    p.kriging.variable = "v";
    p.kriging.type = KrigeParams::Type::Simple;
    p.kriging.search.radii = {5.0, 5.0, 5.0};
    p.kriging.search.max_data = 8;
    p.realizations = 2;
    p.seed = 7;
    p.multiple_grid_levels = 3;
    const GridDef g{5, 5, 1, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0};
    JobContext ctx(1);
    auto st = estim::sgsim(in, p, g, scratch("n1"), ctx);
    REQUIRE(st);
    for (float z : all_values(*st)) CHECK(std::isfinite(z));
    // draw_path directly: empty and single-node levels.
    estim::sim::Rng rng(1, 0);
    std::vector<std::int64_t> path;
    estim::sim::draw_path({{}, {5}, {}, {1, 2, 3}}, rng, path);
    REQUIRE(path.size() == 4);
    CHECK(path[0] == 5);
    std::vector<std::int64_t> tail(path.begin() + 1, path.end());
    std::sort(tail.begin(), tail.end());
    CHECK(tail == std::vector<std::int64_t>{1, 2, 3});
}

TEST_CASE("N-2: unlimited vertical radius with a finite major radius equals brute force", "[neon][n2][search]") {
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> u(0.0, 100.0), uz(0.0, 40.0);
    std::vector<double> x, y, z;
    for (int i = 0; i < 100; ++i) {
        x.push_back(u(rng));
        y.push_back(u(rng));
        z.push_back(uz(rng));
    }
    SearchParams p;
    p.radii = {50.0, 50.0, 1e21};
    p.max_data = 200;
    auto s = estim::NeighborSearch::create(x, y, z, p);
    REQUIRE(s);
    estim::NeighborSearch::Scratch sc;
    std::vector<estim::Neighbor> nb;
    for (double q : {10.0, 50.0, 90.0}) {
        s->find(q, q, 20.0, nb, sc);
        std::size_t ref = 0;
        for (std::size_t i = 0; i < x.size(); ++i)
            ref += (x[i] - q) * (x[i] - q) + (y[i] - q) * (y[i] - q) <= 50.0 * 50.0 ? 1u : 0u;
        CHECK(nb.size() == ref);
    }
}

TEST_CASE("N-3: replicates under an error nugget give the analytic average and variance", "[neon][n2][krige]") {
    // Two measurements at one place with error variance e: OK estimate (a+b)/2 and
    // noise-free kriging variance e/2. Also for two data 1e-9 apart (inside zero_tol).
    const double e = 0.5;
    const VariogramModel m = sph(0.0, e, 1.0, 40.0);
    KrigeParams p;
    p.type = KrigeParams::Type::Ordinary;
    p.variable = "v";
    p.search.min_data = 1;
    p.search.max_data = 2;
    p.variance_includes_error_nugget = false;
    GridDef g;
    g.nx = g.ny = 1;
    g.xmn = 50.0;
    g.ymn = 50.0;
    JobContext ctx;
    for (double sep : {0.0, 1e-9}) {
        INFO("separation " << sep);
        const Dataset d = points({50.0, 50.0 + sep, 0.0}, {50.0, 50.0, 1000.0}, {2.0, 4.0, 100.0});
        auto r = estim::krige3d(d, m, p, g, ctx);
        REQUIRE(r);
        CHECK(r->bands[0][0] == Approx(3.0).epsilon(1e-9));
        CHECK(r->bands[1][0] == Approx(e / 2.0).epsilon(1e-6));
    }
}

TEST_CASE("N-10: native sisim categorical takes the global pdf (not cdf) from the data", "[neon][n2][sisim]") {
    // Categories 1, 2, 3 with data proportions 0.2, 0.5, 0.3 and no global pdf given:
    // pure nugget indicator models, so every node draws from the global pdf.
    std::vector<double> x, y, v;
    for (int i = 0; i < 10; ++i) {
        x.push_back(-100.0 - i);   // outside the grid and the search: they only set the pdf
        y.push_back(-100.0);
        v.push_back(i < 2 ? 1.0 : (i < 7 ? 2.0 : 3.0));
    }
    const Dataset d = points(x, y, v);
    IndicatorModelSet ims;
    ims.cutoffs = {1.0, 2.0, 3.0};
    VariogramModel nug;
    nug.nugget_micro = 0.2;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = 1e-9;
    s.length = 1.0;
    nug.structures = {s};
    ims.models = {nug, nug, nug};
    SimInputs in;
    in.data = &d;
    in.indicator_models = &ims;
    SimParams p;
    p.kriging.variable = "v";
    p.kriging.type = KrigeParams::Type::Simple;
    p.kriging.search.radii = {3.0, 3.0, 3.0};
    p.kriging.search.max_data = 4;
    p.realizations = 10;
    p.seed = 99;
    estim::SisimOptions opt;
    opt.categorical = true;
    JobContext ctx;
    const GridDef g{30, 30, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};
    auto st = estim::sisim(in, p, g, scratch("n10"), ctx, opt);
    REQUIRE(st);
    double n1 = 0, n2 = 0, n3 = 0, n = 0;
    for (float z : all_values(*st)) {
        n1 += z == 1.f;
        n2 += z == 2.f;
        n3 += z == 3.f;
        n += 1;
    }
    // A cdf (0.2, 0.7, 1.0) used as a pdf would give 0.105 / 0.368 / 0.526.
    CHECK(n1 / n == Approx(0.2).margin(0.02));
    CHECK(n2 / n == Approx(0.5).margin(0.02));
    CHECK(n3 / n == Approx(0.3).margin(0.02));
}

TEST_CASE("N-27: sgsim refuses tail parameters that give NaN values", "[neon][n2][sgsim]") {
    const Dataset d = points({2.0, 7.0, 12.0}, {3.0, 8.0, 1.0}, {-1.0, 0.5, 2.0});
    const VariogramModel m = sph(0.0, 0.0, 1.0, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    SimParams p;
    p.kriging.variable = "v";
    p.kriging.type = KrigeParams::Type::Simple;
    p.kriging.search.radii = {15.0, 15.0, 15.0};
    p.realizations = 1;
    const GridDef g{8, 8, 1, 0.5, 0.5, 0.5, 2.0, 2.0, 1.0};
    JobContext ctx;
    p.upper_tail = {2, 0.0};
    CHECK_FALSE(estim::sgsim(in, p, g, scratch("n27a"), ctx));
    p.upper_tail = {2, std::numeric_limits<double>::infinity()};
    CHECK_FALSE(estim::sgsim(in, p, g, scratch("n27b"), ctx));
    p.upper_tail = {1, 1.0};
    p.lower_tail = {2, -1.0};
    CHECK_FALSE(estim::sgsim(in, p, g, scratch("n27c"), ctx));
    // Hyperbolic upper tail needs a positive largest value: -1..-0.1 data are refused.
    const Dataset neg = points({2.0, 7.0, 12.0}, {3.0, 8.0, 1.0}, {-1.0, -0.5, -0.1});
    in.data = &neg;
    p.lower_tail = {1, 1.0};
    p.upper_tail = {4, 1.5};
    CHECK_FALSE(estim::sgsim(in, p, g, scratch("n27d"), ctx));
    // A valid hyperbolic tail on positive data runs and gives finite values.
    const Dataset pos = points({2.0, 7.0, 12.0}, {3.0, 8.0, 1.0}, {1.0, 2.0, 3.0});
    in.data = &pos;
    auto ok = estim::sgsim(in, p, g, scratch("n27e"), ctx);
    REQUIRE(ok);
    for (float z : all_values(*ok)) CHECK(std::isfinite(z));
}

TEST_CASE("N-28: GslibKb2d tie order honours the cross-validation exclusion", "[neon][n2][search]") {
    std::vector<double> x, y, z;
    for (int i = 0; i < 20; ++i) {
        x.push_back(5.0 * (i % 5));
        y.push_back(5.0 * (i / 5));
        z.push_back(0.0);
    }
    SearchParams p;
    p.radii = {30.0, 30.0, 30.0};
    p.max_data = 6;
    auto s = estim::NeighborSearch::create(x, y, z, p, estim::TieOrder::GslibKb2d);
    REQUIRE(s);
    estim::NeighborSearch::Scratch sc;
    std::vector<estim::Neighbor> nb;
    s->find(x[7], y[7], 0.0, nb, sc, 1e-6);
    REQUIRE(nb.size() == 6);
    for (const auto& n : nb) CHECK(n.index != 7);
    s->find(x[7], y[7], 0.0, nb, sc);   // no exclusion: the datum itself comes first
    REQUIRE(!nb.empty());
    CHECK(nb.front().index == 7);
}

TEST_CASE("N-29: sisim tabulated lower tail keeps data at zmin", "[neon][n2][sisim]") {
    // Zero-inflated data: half the data are 0 = zmin, nothing in (0, 0.5]. With the
    // closed lowest class, class-0 draws reproduce exact zeros.
    std::vector<double> x, y, v;
    for (int i = 0; i < 20; ++i) {
        x.push_back(0.3 + 0.9 * i);
        y.push_back(0.3 + 0.7 * (i % 7));
        v.push_back(i % 2 == 0 ? 0.0 : 1.0 + 0.1 * i);
    }
    const Dataset d = points(x, y, v);
    IndicatorModelSet ims;
    ims.cutoffs = {0.5, 1.5, 2.5};
    ims.models = {sph(0.0, 0.0, 0.25, 5.0), sph(0.0, 0.0, 0.2, 5.0), sph(0.0, 0.0, 0.15, 5.0)};
    SimInputs in;
    in.data = &d;
    in.indicator_models = &ims;
    SimParams p;
    p.kriging.variable = "v";
    p.kriging.type = KrigeParams::Type::Simple;
    p.kriging.search.radii = {8.0, 8.0, 8.0};
    p.kriging.search.max_data = 12;
    p.realizations = 4;
    p.seed = 3;
    p.assign_data_to_nodes = false;
    estim::SisimOptions opt;
    opt.lower = {3, 1.0};
    JobContext ctx;
    const GridDef g{20, 20, 1, 0.0, 0.0, 0.5, 1.0, 1.0, 1.0};
    auto st = estim::sisim(in, p, g, scratch("n29"), ctx, opt);
    REQUIRE(st);
    std::size_t zeros = 0, low = 0;
    for (float z : all_values(*st)) {
        if (z <= 0.5f) ++low;
        if (z == 0.0f) ++zeros;
    }
    REQUIRE(low > 100);
    // The ten table values 0 own 95 % of the class (the last half weight interpolates
    // up to the cutoff); before the fix no value was tabulated and no draw was 0.
    CHECK(static_cast<double>(zeros) / static_cast<double>(low) > 0.8);
}

TEST_CASE("N-30: the residual check scales with C(0)", "[neon][n2][sim]") {
    // Two free data at the same place: the OK system is singular. With C(0) = 1e-10 the
    // old absolute floor (1e-6) accepted whatever LU returned. LU is backward stable, so
    // a finite wrong answer is hard to provoke; the test pins the scale-relative rule:
    // an accepted solution satisfies the covariance rows to 1e-6·C(0), and a regular
    // system is accepted at any scale.
    estim::sim::KrigeWork wk;
    double var = 0.0;
    for (double c0 : {1.0, 1e-10}) {
        auto cov = estim::CovarianceModel::create(sph(0.0, 0.0, c0, 10.0));
        REQUIRE(cov);
        std::vector<estim::sim::Neigh> nb = {{1.0, 1.0, 0.0, 0, -1}, {1.0, 1.0, 0.0, 1, -1}, {4.0, 2.0, 0.0, 2, -1}};
        INFO("c0 " << c0);
        const bool ok = estim::sim::krige(*cov, nb, 2.0, 2.0, 0.0, true, wk, var);
        if (ok) {
            // Only acceptable if it is a genuine solution of the system.
            const Eigen::VectorXd res = wk.a * wk.w - wk.r;
            CHECK(res.head(3).cwiseAbs().maxCoeff() <= 1e-6 * c0);
        }
        // A regular system of the same scale is still solved.
        std::vector<estim::sim::Neigh> good = {{1.0, 1.0, 0.0, 0, -1}, {4.0, 2.0, 0.0, 2, -1}};
        REQUIRE(estim::sim::krige(*cov, good, 2.0, 2.0, 0.0, true, wk, var));
        CHECK(wk.w(0) + wk.w(1) == Approx(1.0).epsilon(1e-9));
        CHECK(var >= 0.0);
    }
}

TEST_CASE("N-31: free and node data share max_data; neighbours come nearest first", "[neon][n2][sim]") {
    const GridDef def{10, 10, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};
    const auto g = estim::sim::make_node_grid(def);
    estim::sim::Samples s;
    // 6 data on nodes and 6 data off the grid (free), all near node (5,5).
    for (int i = 0; i < 6; ++i) {
        s.x.push_back(3.5 + i);
        s.y.push_back(5.5);
        s.z.push_back(0.5);
    }
    for (int i = 0; i < 6; ++i) {
        s.x.push_back(5.5 + 0.1 * i);
        s.y.push_back(10.6 + 0.2 * i);   // just outside the grid (ymax = 10)
        s.z.push_back(0.5);
    }
    s.v.assign(12, 1.0);
    s.w.assign(12, 1.0);
    for (std::size_t i = 0; i < 12; ++i) s.rows.push_back(i);
    const auto asg = estim::sim::assign_data(g, s, true);
    REQUIRE(asg.free_data.size() == 6);
    SearchParams sp;
    sp.radii = {20.0, 20.0, 20.0};
    sp.max_data = 8;
    auto tmpl = estim::sim::build_template(g, sp, 1000);
    REQUIRE(tmpl);
    std::vector<double> fx, fy, fz;
    for (auto d : asg.free_data) {
        fx.push_back(s.x[d]);
        fy.push_back(s.y[d]);
        fz.push_back(s.z[d]);
    }
    auto fs_ = estim::NeighborSearch::create(fx, fy, fz, sp);
    REQUIRE(fs_);
    estim::sim::Neighbourhood::Config nc;
    nc.max_data = 8;
    nc.max_nodes = 0;
    const estim::sim::Neighbourhood hood(g, s, asg, *tmpl, &*fs_, asg.free_data, nc);
    std::vector<char> known(static_cast<std::size_t>(g.n), 0);
    for (std::size_t n = 0; n < known.size(); ++n) known[n] = asg.node_datum[n] >= 0 ? 1 : 0;
    std::vector<estim::sim::Neigh> out;
    estim::NeighborSearch::Scratch sc;
    std::vector<estim::Neighbor> tmp;
    hood.gather(def.index(5, 7, 0), known, out, sc, tmp);
    CHECK(out.size() == 8);   // was 6 free + 6 node data = 12
    for (std::size_t i = 1; i < out.size(); ++i) CHECK(out[i - 1].d2 <= out[i].d2);
}

TEST_CASE("N-63: a node exactly on the search radius is in the template", "[neon][n2][sim]") {
    // sqrt(0.7²)/0.1 = 6.999999999999999: the old truncation stopped at offset 6.
    const GridDef def{20, 1, 1, 0.0, 0.0, 0.0, 0.1, 1.0, 1.0};
    const auto g = estim::sim::make_node_grid(def);
    SearchParams sp;
    sp.radii = {0.7, 0.7, 0.7};
    auto t = estim::sim::build_template(g, sp, 1000);
    REQUIRE(t);
    bool has7 = false;
    for (const auto& o : t->off) has7 = has7 || (o[0] == 7 && o[1] == 0 && o[2] == 0);
    CHECK(has7);
    CHECK(t->off.size() == 14);   // offsets -7..7 without 0
}
