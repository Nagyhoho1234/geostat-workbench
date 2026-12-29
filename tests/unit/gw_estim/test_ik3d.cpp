// native.ik3d (D46): order relations, the indicator rule, simple/ordinary IK,
// median IK, unestimated nodes, the contract helpers and the registry.
#include "gw/estim/ik3d.hpp"
#include "gw/estim/krige3d.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;

namespace {

VariogramModel sph(double nugget, double sill, double range) {
    VariogramModel m;
    m.nugget_micro = nugget;
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = range;
    m.structures.push_back(s);
    return m;
}

Dataset line_data() {
    Dataset d;
    d.name = "pts";
    d.columns = {{"x", {0.0, 10.0, 20.0, 30.0, 40.0}}, {"y", {0.0, 0.0, 0.0, 0.0, 0.0}},
                 {"v", {1.0, 2.0, 3.0, 4.0, 5.0}}};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

GridDef line_grid() {
    GridDef g;
    g.nx = 5;
    g.ny = 1;
    g.xmn = 0.0;
    g.xsiz = 10.0;
    return g;
}

IndicatorModelSet three_cutoffs() {
    IndicatorModelSet s;
    s.cutoffs = {1.5, 3.0, 4.5};
    s.models = {sph(0.0, 0.2, 25.0), sph(0.0, 0.25, 25.0), sph(0.0, 0.2, 25.0)};
    return s;
}

}  // namespace

TEST_CASE("order relations: clip to [0,1], average of upward and downward corrections", "[gw_estim][ik3d]") {
    std::size_t moved = 0;
    double mx = 0.0;
    auto out = estim::correct_order_relations({0.3, 0.2, 0.6, 1.2}, &moved, &mx);
    // up:   0.3 0.3 0.6 1.0   down: 0.2 0.2 0.6 1.0
    REQUIRE(out.size() == 4);
    CHECK(out[0] == Approx(0.25));
    CHECK(out[1] == Approx(0.25));
    CHECK(out[2] == Approx(0.6));
    CHECK(out[3] == Approx(1.0));
    CHECK(moved == 3);
    CHECK(mx == Approx(0.2));
    auto ok = estim::correct_order_relations({-0.1, 0.4, 0.9}, &moved);
    CHECK(ok[0] == 0.0);
    CHECK(moved == 1);
    for (std::size_t i = 1; i < out.size(); ++i) CHECK(out[i] >= out[i - 1]);
}

TEST_CASE("native.ik3d is exact at the data with no nugget (indicator z <= cutoff)", "[gw_estim][ik3d]") {
    Dataset d = line_data();
    IndicatorModelSet set = three_cutoffs();
    IndicatorKrigeParams p;
    p.variable = "v";
    p.search.radii = {100.0, 100.0, 100.0};
    p.search.max_data = 5;
    JobContext ctx;
    for (auto type : {IndicatorKrigeParams::Type::Ordinary, IndicatorKrigeParams::Type::Simple}) {
        p.type = type;
        std::vector<std::string> notes;
        auto g = estim::ik3d({&d, &set}, p, line_grid(), ctx, {}, &notes);
        REQUIRE(g);
        REQUIRE(g->bands.size() == 3);
        CHECK(g->band_names[1] == "prob_le_3");
        CHECK(g->band_note("prob_le_3") == "P(Z <= 3)");
        const std::vector<double> v = {1, 2, 3, 4, 5};
        for (std::size_t k = 0; k < 3; ++k)
            for (std::size_t i = 0; i < 5; ++i)
                CHECK(g->bands[k][i] == Approx(v[i] <= set.cutoffs[k] ? 1.0 : 0.0).margin(1e-9));
        bool has_cdf_note = false;
        for (const auto& n : notes) has_cdf_note = has_cdf_note || n.rfind("global cdf from the data", 0) == 0;
        CHECK(has_cdf_note);
    }
}

TEST_CASE("native.ik3d: without data in range simple IK returns the global cdf", "[gw_estim][ik3d]") {
    Dataset d = line_data();
    IndicatorModelSet set = three_cutoffs();
    IndicatorKrigeParams p;
    p.variable = "v";
    p.type = IndicatorKrigeParams::Type::Simple;
    p.global_cdf = {0.1, 0.5, 0.9};
    p.search.radii = {1.0, 1.0, 1.0};   // nothing within reach of the far nodes
    p.search.min_data = 0;
    GridDef g = line_grid();
    g.xmn = 5.0;   // nodes half-way between the data
    JobContext ctx;
    auto out = estim::ik3d({&d, &set}, p, g, ctx);
    REQUIRE(out);
    for (std::size_t k = 0; k < 3; ++k) CHECK(out->bands[k][0] == Approx(p.global_cdf[k]));
    // With min_data 1 the same nodes are unestimated.
    p.search.min_data = 1;
    auto un = estim::ik3d({&d, &set}, p, g, ctx);
    REQUIRE(un);
    CHECK(std::isnan(un->bands[0][0]));
}

TEST_CASE("native.ik3d: median IK equals full IK with the same model at every cutoff", "[gw_estim][ik3d]") {
    Dataset d = line_data();
    IndicatorModelSet full = three_cutoffs();
    full.models = {sph(0.1, 0.9, 30.0), sph(0.1, 0.9, 30.0), sph(0.1, 0.9, 30.0)};
    IndicatorModelSet median = full;
    median.median_ik = true;
    median.models = {sph(0.1, 0.9, 30.0)};
    IndicatorKrigeParams p;
    p.variable = "v";
    p.search.radii = {100.0, 100.0, 100.0};
    GridDef g = line_grid();
    g.xmn = 3.0;
    JobContext ctx;
    auto a = estim::ik3d({&d, &full}, p, g, ctx);
    auto b = estim::ik3d({&d, &median}, p, g, ctx);
    REQUIRE(a);
    REQUIRE(b);
    for (std::size_t k = 0; k < 3; ++k)
        for (std::size_t i = 0; i < 5; ++i) CHECK(a->bands[k][i] == Approx(b->bands[k][i]).margin(1e-12));
}

TEST_CASE("native.ik3d: raw values without the order-relation correction, ccdf monotone with it", "[gw_estim][ik3d]") {
    Dataset d = line_data();
    IndicatorModelSet set;
    set.cutoffs = {1.5, 3.0, 4.5};
    // Very different models per cutoff make order-relation violations likely.
    set.models = {sph(0.0, 1.0, 50.0), sph(0.9, 0.1, 5.0), sph(0.0, 1.0, 50.0)};
    IndicatorKrigeParams p;
    p.variable = "v";
    p.type = IndicatorKrigeParams::Type::Simple;
    p.global_cdf = {0.6, 0.1, 0.95};
    p.search.radii = {100.0, 100.0, 100.0};
    GridDef g = line_grid();
    g.xmn = 5.0;
    JobContext ctx;
    auto fixed = estim::ik3d({&d, &set}, p, g, ctx);
    p.order_relations = false;
    auto raw = estim::ik3d({&d, &set}, p, g, ctx);
    REQUIRE(fixed);
    REQUIRE(raw);
    bool any_violation = false;
    for (std::size_t i = 0; i < 5; ++i) {
        std::vector<double> r;
        for (std::size_t k = 0; k < 3; ++k) r.push_back(raw->bands[k][i]);
        const auto c = estim::correct_order_relations(r);
        for (std::size_t k = 0; k < 3; ++k) CHECK(fixed->bands[k][i] == Approx(c[k]));
        for (std::size_t k = 1; k < 3; ++k) {
            CHECK(fixed->bands[k][i] >= fixed->bands[k - 1][i] - 1e-12);
            any_violation = any_violation || raw->bands[k][i] < raw->bands[k - 1][i];
        }
    }
    CHECK(any_violation);
}

TEST_CASE("indicator kriging contract helpers", "[gw_estim][ik3d]") {
    IndicatorModelSet s = three_cutoffs();
    CHECK(validate_indicator_models(s));
    s.cutoffs = {3.0, 1.5, 4.5};
    CHECK_FALSE(validate_indicator_models(s));
    s = three_cutoffs();
    s.models.pop_back();
    CHECK_FALSE(validate_indicator_models(s));
    s.median_ik = true;
    CHECK(validate_indicator_models(s));
    IndicatorModelSet unb = three_cutoffs();
    Structure pw;
    pw.type = StructureType::Power;
    pw.sill = 1.0;
    pw.power = 1.0;
    unb.models[0].structures = {pw};
    CHECK_FALSE(validate_indicator_models(unb));

    Dataset d = line_data();
    d.weights.push_back(WeightSet{"declus", {4.0, 1.0, 1.0, 1.0, 1.0}, std::nullopt});
    IndicatorKrigeParams p;
    p.variable = "v";
    auto eq = indicator_global_cdf(d, three_cutoffs(), p);
    REQUIRE(eq);
    CHECK((*eq)[0] == Approx(0.2));   // 1 of 5 data <= 1.5
    CHECK((*eq)[1] == Approx(0.6));   // 3 of 5 (3 counts: z <= cutoff)
    p.weight_set = "declus";
    auto w = indicator_global_cdf(d, three_cutoffs(), p);
    REQUIRE(w);
    CHECK((*w)[0] == Approx(0.5));    // 4 of 8
    p.global_cdf = {0.1, 0.2};
    CHECK_FALSE(indicator_global_cdf(d, three_cutoffs(), p));
    CHECK(indicator_band_name(0.5) == "prob_le_0.5");
    CHECK(indicator_krige_type_from_name("sk") == IndicatorKrigeParams::Type::Simple);
    CHECK(indicator_krige_type_name(IndicatorKrigeParams::Type::Ordinary) == "ordinary");
    CHECK(service_kind_name(ServiceKind::IndicatorKriger) == "indicator_kriger");

    ServiceRegistry reg;
    estim::register_estim_services(reg);
    REQUIRE(reg.info(ids::kIk3D));
    CHECK(reg.default_id(ServiceKind::IndicatorKriger) == std::string(ids::kIk3D));
    auto k = reg.create<IIndicatorKriger>(ids::kIk3D);
    REQUIRE(k);
    JobContext ctx;
    IndicatorModelSet set = three_cutoffs();
    IndicatorKrigeParams q;
    q.variable = "v";
    q.search.radii = {100.0, 100.0, 100.0};
    CHECK(k->run({&d, &set}, q, line_grid(), ctx));
    CHECK_FALSE(k->run_notes().empty());
    q.variable = "nope";
    CHECK_FALSE(k->run({&d, &set}, q, line_grid(), ctx));
}
