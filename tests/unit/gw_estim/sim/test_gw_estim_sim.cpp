// Unit tests of native simulation (WS11): normal-score helpers, postsim on a
// hand-made stack, determinism (seed, thread count), cancellation and
// progress, data reproduction, SISIM categorical / continuous behaviour,
// service registration and the project seed.
#include "gw/estim/sim.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <numeric>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / "gw_unit_sim";
    fs::create_directories(dir);
    return dir / (name + ".gwgrid");
}

VariogramModel sph(double nugget, double sill, double a) {
    VariogramModel m;
    m.nugget_micro = nugget;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = a;
    m.structures = {s};
    return m;
}

// Small 2D dataset: values on a few scattered points.
Dataset points(std::vector<double> x, std::vector<double> y, std::vector<double> v) {
    Dataset d;
    d.columns = {Column{"x", std::move(x)}, Column{"y", std::move(y)}, Column{"v", std::move(v)}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

Dataset sample_data() {
    return points({2.2, 7.9, 13.1, 4.6, 17.5, 11.0, 15.8, 1.1, 9.4, 18.6},
                  {3.4, 1.2, 6.6, 12.9, 3.3, 17.1, 14.2, 18.4, 9.9, 9.1},
                  {1.5, 0.3, 4.2, 2.2, 7.9, 0.9, 3.3, 1.1, 12.5, 5.0});
}

SimParams sg_params(std::int64_t nreal, std::int64_t seed) {
    SimParams p;
    p.kriging.variable = "v";
    p.kriging.type = KrigeParams::Type::Simple;
    p.kriging.search.radii = {15.0, 15.0, 15.0};
    p.kriging.search.max_data = 12;
    p.kriging.search.min_data = 0;
    p.realizations = nreal;
    p.seed = seed;
    p.multiple_grid_levels = 2;
    return p;
}

const GridDef kGrid{20, 20, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};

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

TEST_CASE("normal_quantile inverts normal_cdf", "[sim][nscore]") {
    for (double p : {1e-12, 1e-6, 0.001, 0.02425, 0.1, 0.3, 0.5, 0.7, 0.9, 0.97575, 0.999, 1 - 1e-9}) {
        const double y = estim::normal_quantile(p);
        CHECK(estim::normal_cdf(y) == Approx(p).epsilon(1e-12).margin(1e-15));
    }
    CHECK(estim::normal_quantile(0.5) == Approx(0.0).margin(1e-15));
    CHECK(estim::normal_quantile(0.975) == Approx(1.959963984540054).epsilon(1e-13));
}

TEST_CASE("normal-score table, forward and back transform", "[sim][nscore]") {
    const std::vector<double> v{3.0, 1.0, 2.0, 2.0, 10.0};
    auto t = estim::normal_score_table(v, {});
    REQUIRE(t);
    REQUIRE(t->table.size() == 5);
    CHECK(t->table.front().first == 1.0);
    // Ties share a score: cdf interval [0.2, 0.6] -> centre 0.4.
    CHECK(t->table[1].second == t->table[2].second);
    CHECK(t->table[1].second == Approx(estim::normal_quantile(0.4)));
    CHECK(t->table[0].second == Approx(estim::normal_quantile(0.1)));
    // Round trip at the table values.
    for (double z : {1.0, 2.0, 3.0, 10.0}) CHECK(estim::back_transform(*t, estim::forward_transform(*t, z)) == Approx(z));
    // Between entries: monotone.
    CHECK(estim::forward_transform(*t, 2.5) > estim::forward_transform(*t, 2.0));
    CHECK(estim::forward_transform(*t, 2.5) < estim::forward_transform(*t, 3.0));
    // Tails: linear in cdf to zmin / zmax.
    t->zmin = 0.0;
    t->zmax = 20.0;
    CHECK(estim::back_transform(*t, -9.0) == Approx(0.0).margin(1e-9));
    CHECK(estim::back_transform(*t, 9.0) == Approx(20.0).margin(1e-9));
    const double y1 = t->table.front().second;
    // Half of the lower-tail cdf -> half way between zmin and z1.
    CHECK(estim::back_transform(*t, estim::normal_quantile(0.5 * estim::normal_cdf(y1))) == Approx(0.5));
    // Hyperbolic upper tail stays above the last value and below zmax.
    t->upper = {4, 1.5};
    const double zu = estim::back_transform(*t, 2.5);
    CHECK(zu > 10.0);
    CHECK(zu <= 20.0);
    // Weighted table: a heavy datum shifts the scores.
    auto tw = estim::normal_score_table(std::vector<double>{1.0, 2.0}, std::vector<double>{3.0, 1.0});
    REQUIRE(tw);
    CHECK(tw->table[0].second == Approx(estim::normal_quantile(0.375)));
    CHECK(tw->table[1].second == Approx(estim::normal_quantile(0.875)));
}

TEST_CASE("postsim on a hand-made stack", "[sim][postsim]") {
    const GridDef def{2, 1, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};
    auto st = GridStack::create(def, 4, scratch("post"));
    REQUIRE(st);
    const float r0[] = {1.f, 5.f}, r1[] = {2.f, 5.f}, r2[] = {3.f, NAN}, r3[] = {4.f, 5.f};
    REQUIRE(st->write(0, r0));
    REQUIRE(st->write(1, r1));
    REQUIRE(st->write(2, r2));
    REQUIRE(st->write(3, r3));
    JobContext ctx;
    using O = estim::PostsimParams::Output;
    estim::PostsimParams p;
    auto e = estim::postsim(*st, p, ctx);
    REQUIRE(e);
    CHECK((*e->band("etype"))[0] == Approx(2.5));
    CHECK((*e->band("variance"))[0] == Approx(1.25));
    CHECK((*e->band("etype"))[1] == Approx(5.0));
    CHECK((*e->band("variance"))[1] == Approx(0.0));
    p.output = O::Probability;
    p.param = 2.5;
    auto pr = estim::postsim(*st, p, ctx);
    REQUIRE(pr);
    CHECK((*pr->band("prob_above"))[0] == Approx(0.5));
    CHECK((*pr->band("mean_above"))[0] == Approx(3.5));
    CHECK((*pr->band("mean_below"))[0] == Approx(1.5));
    CHECK((*pr->band("prob_above"))[1] == Approx(1.0));
    CHECK(std::isnan((*pr->band("mean_below"))[1]));
    p.output = O::Quantile;
    p.param = 0.5;
    auto q = estim::postsim(*st, p, ctx);
    REQUIRE(q);
    CHECK((*q->band("quantile"))[0] == Approx(2.5));
    p.param = 0.1;   // below the first centre (0.125): the minimum
    q = estim::postsim(*st, p, ctx);
    CHECK((*q->band("quantile"))[0] == Approx(1.0));
    p.output = O::Interval;
    p.param = 0.5;   // cdf 0.25 and 0.75: positions 0.5 and 2.5
    auto iv = estim::postsim(*st, p, ctx);
    REQUIRE(iv);
    CHECK((*iv->band("lower"))[0] == Approx(1.5));
    CHECK((*iv->band("upper"))[0] == Approx(3.5));
    // Trimming removes values.
    p.output = O::EtypeVariance;
    p.tmax = 3.0;
    auto t = estim::postsim(*st, p, ctx);
    CHECK((*t->band("etype"))[0] == Approx(1.5));
    CHECK(std::isnan((*t->band("etype"))[1]));
    p.output = O::Quantile;
    p.param = 1.5;
    CHECK(!estim::postsim(*st, p, ctx));
}

TEST_CASE("sgsim is deterministic for a seed and independent of the thread count", "[sim][sgsim][determinism]") {
    const Dataset d = sample_data();
    const VariogramModel m = sph(0.1, 0.9, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    const SimParams p = sg_params(6, 69069);
    JobContext one(1), four(4), many(0);
    auto a = estim::sgsim(in, p, kGrid, scratch("det_a"), one);
    auto b = estim::sgsim(in, p, kGrid, scratch("det_b"), four);
    auto c = estim::sgsim(in, p, kGrid, scratch("det_c"), many);
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(c);
    const auto va = all_values(*a), vb = all_values(*b), vc = all_values(*c);
    CHECK(va == vb);
    CHECK(va == vc);
    for (float x : va) CHECK(std::isfinite(x));
    SimParams p2 = p;
    p2.seed = 69071;
    auto e = estim::sgsim(in, p2, kGrid, scratch("det_e"), one);
    REQUIRE(e);
    CHECK(all_values(*e) != va);
    // Realizations differ from one another.
    auto r0 = a->read(0), r1 = a->read(1);
    CHECK(*r0 != *r1);
}

TEST_CASE("sgsim reproduces the data and honours the value range", "[sim][sgsim]") {
    const Dataset d = sample_data();
    const VariogramModel m = sph(0.0, 1.0, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    SimParams p = sg_params(5, 12345);
    estim::Sgsim sim;
    JobContext ctx;
    auto st = sim.run(in, p, kGrid, scratch("repro"), ctx);
    REQUIRE(st);
    // A table was built from the data (no session table): one note says so.
    const auto notes = sim.run_notes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("table built") != n.npos; }));
    const auto& x = d.columns[0].values;
    const auto& y = d.columns[1].values;
    const auto& v = d.columns[2].values;
    for (std::int64_t r = 0; r < st->realizations(); ++r) {
        auto real = st->read(r);
        REQUIRE(real);
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto ix = std::int64_t(std::floor(x[i])), iy = std::int64_t(std::floor(y[i]));
            CHECK((*real)[std::size_t(kGrid.index(ix, iy))] == float(v[i]));
        }
        for (float z : *real) {
            CHECK(z >= 0.3f);
            CHECK(z <= 12.5f);
        }
    }
    // Without assignment the nodes are not forced, but values stay in range.
    p.assign_data_to_nodes = false;
    auto st2 = estim::sgsim(in, p, kGrid, scratch("repro2"), ctx);
    REQUIRE(st2);
}

TEST_CASE("sgsim with a session transform table and normal-score columns", "[sim][sgsim]") {
    Dataset d = sample_data();
    auto t = estim::normal_score_table(d.columns[2].values, {});
    REQUIRE(t);
    t->source_variable = "v";
    t->zmin = 0.0;
    t->zmax = 15.0;
    const VariogramModel m = sph(0.1, 0.9, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    in.transform = &*t;
    SimParams p = sg_params(3, 99);
    JobContext ctx;
    auto a = estim::sgsim(in, p, kGrid, scratch("trn_a"), ctx);
    REQUIRE(a);
    // Same thing through a normal-score column and a table of another variable.
    Column ns{"v_ns", {}};
    for (double z : d.columns[2].values) ns.values.push_back(estim::forward_transform(*t, z));
    d.columns.push_back(ns);
    SimParams q = p;
    q.kriging.variable = "v_ns";
    std::vector<std::string> notes;
    auto b = estim::sgsim(in, q, kGrid, scratch("trn_b"), ctx, {}, &notes);
    REQUIRE(b);
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("normal scores") != n.npos; }));
    // Identical except at the data nodes, which hold the scores' back-transform
    // (equal to the data within float precision).
    const auto va = all_values(*a), vb = all_values(*b);
    REQUIRE(va.size() == vb.size());
    for (std::size_t i = 0; i < va.size(); ++i) CHECK(va[i] == Approx(vb[i]).epsilon(1e-5));
    // Gaussian output without back-transform.
    p.back_transform = false;
    auto g = estim::sgsim(in, p, kGrid, scratch("trn_g"), ctx);
    REQUIRE(g);
    const auto vg = all_values(*g);
    const double mean = std::accumulate(vg.begin(), vg.end(), 0.0) / double(vg.size());
    CHECK(std::abs(mean) < 1.0);
}

TEST_CASE("sgsim ordinary kriging, octants and 3D grids run", "[sim][sgsim]") {
    Dataset d = sample_data();
    d.columns.push_back(Column{"z", {0.5, 1.5, 2.5, 3.5, 0.5, 1.5, 2.5, 3.5, 0.5, 1.5}});
    d.roles[ColumnRole::Z] = {3};
    VariogramModel m = sph(0.05, 0.95, 10.0);
    m.structures[0].aniso = {30.0, 10.0, 0.0, 0.5, 0.3};
    SimInputs in;
    in.data = &d;
    in.model = &m;
    SimParams p = sg_params(2, 5);
    p.kriging.type = KrigeParams::Type::Ordinary;
    p.kriging.search.max_per_octant = 2;
    p.kriging.search.angles = {30.0, 10.0, 0.0};
    p.kriging.search.radii = {20.0, 10.0, 6.0};
    const GridDef g3{10, 10, 4, 1.0, 1.0, 0.5, 2.0, 2.0, 1.0};
    JobContext ctx;
    auto st = estim::sgsim(in, p, g3, scratch("ok3d"), ctx);
    REQUIRE(st);
    for (float z : all_values(*st)) CHECK(std::isfinite(z));
    p.kriging.type = KrigeParams::Type::UniversalDrift;
    CHECK(!estim::sgsim(in, p, g3, scratch("ok3d_u"), ctx));
}

TEST_CASE("simulation honours cancellation and reports progress", "[sim][cancel]") {
    const Dataset d = sample_data();
    const VariogramModel m = sph(0.1, 0.9, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    SimParams p = sg_params(4, 3);
    const GridDef big{120, 120, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};
    {
        JobContext ctx(2);
        std::atomic<int> calls{0};
        ctx.set_progress_callback([&](double f, std::string_view) {
            if (++calls == 3) ctx.request_cancel();
            CHECK(f >= 0.0);
            CHECK(f <= 1.0);
        });
        auto st = estim::sgsim(in, p, big, scratch("cancel"), ctx);
        REQUIRE(!st);
        CHECK(st.error().code == ErrorCode::Cancelled);
    }
    {
        JobContext ctx(1);
        double last = -1.0;
        bool monotone = true;
        ctx.set_progress_callback([&](double f, std::string_view) {
            if (f < last) monotone = false;
            last = f;
        });
        p.realizations = 2;
        auto st = estim::sgsim(in, p, kGrid, scratch("progress"), ctx);
        REQUIRE(st);
        CHECK(monotone);
        CHECK(last == 1.0);
    }
    {
        IndicatorModelSet ims{{1.0, 3.0}, {sph(0.1, 0.9, 6.0)}, true};
        SimInputs si;
        si.data = &d;
        si.indicator_models = &ims;
        JobContext ctx;
        ctx.request_cancel();
        auto st = estim::sisim(si, p, big, scratch("cancel_si"), ctx);
        REQUIRE(!st);
        CHECK(st.error().code == ErrorCode::Cancelled);
    }
}

TEST_CASE("sisim continuous: data reproduction, range, global cdf", "[sim][sisim]") {
    const Dataset d = sample_data();
    IndicatorModelSet ims;
    ims.cutoffs = {1.0, 2.5, 5.0};
    ims.models = {sph(0.1, 0.9, 6.0), sph(0.1, 0.9, 7.0), sph(0.1, 0.9, 5.0)};
    SimInputs in;
    in.data = &d;
    in.indicator_models = &ims;
    SimParams p = sg_params(8, 4242);
    p.method = SimParams::Method::SequentialIndicator;
    estim::SisimOptions opt;
    opt.zmin = 0.0;
    opt.zmax = 15.0;
    opt.upper = {4, 1.5};
    JobContext ctx;
    std::vector<std::string> notes;
    auto st = estim::sisim(in, p, kGrid, scratch("si_cont"), ctx, opt, &notes);
    REQUIRE(st);
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("global cdf") != n.npos; }));
    const auto& x = d.columns[0].values;
    const auto& y = d.columns[1].values;
    const auto& v = d.columns[2].values;
    for (std::int64_t r = 0; r < st->realizations(); ++r) {
        auto real = st->read(r);
        REQUIRE(real);
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto ix = std::int64_t(std::floor(x[i])), iy = std::int64_t(std::floor(y[i]));
            CHECK((*real)[std::size_t(kGrid.index(ix, iy))] == float(v[i]));
        }
        for (float z : *real) {
            CHECK(z >= 0.0f);
            CHECK(z <= 15.0f);
        }
    }
    // Determinism across thread counts.
    JobContext one(1), three(3);
    auto a = estim::sisim(in, p, kGrid, scratch("si_a"), one, opt);
    auto b = estim::sisim(in, p, kGrid, scratch("si_b"), three, opt);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(all_values(*a) == all_values(*b));
    // Tabulated middle classes and ordinary kriging run as well.
    opt.middle = {3, 1.0};
    p.kriging.type = KrigeParams::Type::Ordinary;
    auto c = estim::sisim(in, p, kGrid, scratch("si_c"), ctx, opt);
    REQUIRE(c);
    // Invalid inputs.
    IndicatorModelSet bad = ims;
    bad.cutoffs = {2.0, 1.0, 3.0};
    in.indicator_models = &bad;
    CHECK(!estim::sisim(in, p, kGrid, scratch("si_bad"), ctx, opt));
}

TEST_CASE("sisim categorical: unconditional proportions match the global pdf", "[sim][sisim]") {
    Dataset d = points({}, {}, {});
    IndicatorModelSet ims;
    ims.cutoffs = {1.0, 2.0, 3.0};
    ims.models = {sph(0.0, 0.2, 5.0), sph(0.0, 0.2, 5.0), sph(0.0, 0.2, 5.0)};
    SimInputs in;
    in.data = &d;
    in.indicator_models = &ims;
    SimParams p = sg_params(20, 31);
    p.kriging.search.max_data = 16;
    estim::SisimOptions opt;
    opt.categorical = true;
    opt.global = {0.2, 0.5, 0.3};
    JobContext ctx;
    auto st = estim::sisim(in, p, kGrid, scratch("si_cat"), ctx, opt);
    REQUIRE(st);
    double n1 = 0, n2 = 0, n3 = 0, n = 0;
    for (float z : all_values(*st)) {
        REQUIRE((z == 1.f || z == 2.f || z == 3.f));
        n1 += z == 1.f;
        n2 += z == 2.f;
        n3 += z == 3.f;
        n += 1;
    }
    // 20 realizations of 400 correlated cells: a few percent.
    CHECK(n1 / n == Approx(0.2).margin(0.06));
    CHECK(n2 / n == Approx(0.5).margin(0.06));
    CHECK(n3 / n == Approx(0.3).margin(0.06));
    // Missing global pdf without data is an error.
    opt.global.clear();
    CHECK(!estim::sisim(in, p, kGrid, scratch("si_cat2"), ctx, opt));
}

TEST_CASE("simulators are registered and take the project seed", "[sim][services]") {
    ServiceRegistry reg;
    estim::register_sim_services(reg);
    estim::register_sim_services(reg);   // twice is harmless
    const auto sims = reg.list(ServiceKind::Simulator);
    CHECK(sims.size() == 2);
    REQUIRE(reg.default_id(ServiceKind::Simulator));
    CHECK(*reg.default_id(ServiceKind::Simulator) == ids::kSgsim);
    auto sg = reg.create<ISimulator>(ids::kSgsim);
    auto si = reg.create<ISimulator>(ids::kSisim);
    REQUIRE(sg);
    REQUIRE(si);
    CHECK(sg->id() == ids::kSgsim);
    CHECK(si->id() == ids::kSisim);

    Project project;
    SimParams p = sg_params(1, 0);
    const auto s1 = estim::take_project_seed(p, project);
    CHECK(p.seed == s1);
    CHECK(s1 % 2 == 1);
    SimParams q = p;
    CHECK(estim::take_project_seed(q, project) != s1);

    const Dataset d = sample_data();
    const VariogramModel m = sph(0.1, 0.9, 8.0);
    SimInputs in;
    in.data = &d;
    in.model = &m;
    JobContext ctx;
    auto st = sg->run(in, p, kGrid, scratch("svc"), ctx);
    REQUIRE(st);
    CHECK(st->realizations() == 1);
    // Missing inputs.
    SimInputs none;
    CHECK(!sg->run(none, p, kGrid, scratch("svc2"), ctx));
    CHECK(!si->run(in, p, kGrid, scratch("svc3"), ctx));
}
