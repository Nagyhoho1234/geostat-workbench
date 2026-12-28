// Integration review fixes in the GSLIB exchange layer (fix/a-gslib-exchange):
//   D-01  missing values exported above the bound tmax (1e30 vs 1e21); realizations below tmin
//   D-04  gamv lag centres (il − 2)·xlag; bin layout
//   M2    isill recorded as ExperimentalVariogram/VariogramMap::standardized; schema default 0
//   H1    gam importer (grid steps, no halving, engine GslibGam); gam binds a GridStack
//   H2    kt3d cross-validation imported as a CrossValidation
//   M9    grid output band names from the schema ("bands")
//   D-07  declus / nscore -999 imported as NaN
//   D-17  .trn written exactly
#include "gslib_test_support.hpp"

#include "gw/gslib/exchange.hpp"
#include "gw/gslib/importers.hpp"

#include "core/ParFile.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>

using Catch::Approx;
using namespace gw;
using namespace gw::gslib;
namespace imp = gw::gslib::importers;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

json par_values(const std::string& program, const fs::path& par) {
    ensure_qt_application();
    auto op = gwtest::op(program);
    QString err;
    auto m = readParFile(op.schema, QString::fromStdWString(par.wstring()), &err);
    REQUIRE(m.has_value());
    return from_variant_map(*m);
}

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

const OutputBinding* output_of(const Operation& op, OutputKind k) {
    for (const auto& o : op.bindings.outputs)
        if (o.kind == k) return &o;
    return nullptr;
}

}  // namespace

TEST_CASE("D-01: point exports write NaN as 1e30, above the bound tmax of 1e21", "[gslib][exchange][D-01]") {
    CHECK(exchange::kMissingHigh > exchange::kTrimLimit);    // trimmed by ".ge. tmax" and ".gt. tmax"
    CHECK(exchange::kMissingLow < -exchange::kTrimLimit);    // trimmed by ".lt. tmin" (postsim)
    CHECK(exchange::kMissingHigh < 3.4e38);                  // fits a Fortran REAL
    Dataset ds = gwtest::cluster_dataset();
    const auto sec = ds.column_index("Secondary");
    REQUIRE(sec);
    ds.columns[*sec].values[3] = std::numeric_limits<double>::quiet_NaN();
    const fs::path dir = gwtest::work_dir("exchange_points");
    REQUIRE(exchange::write_points(dir / "d.dat", ds, {}, exchange::export_shift(ds)).has_value());
    const std::string text = slurp(dir / "d.dat");
    CHECK(text.find("1e+30") != std::string::npos);
    CHECK(text.find("1e+21") == std::string::npos);
    // The importers read the sentinel back as NaN.
    auto back = geoeas::read(dir / "d.dat");
    REQUIRE(back.has_value());
    CHECK(std::isnan(back->columns[*sec][3]));

    // Every schema that exports point data and has trimming limits binds them to ±1e21.
    Project p;
    BindingContext ctx;
    ctx.data = Ref<Dataset>{gwtest::add(p, ds, "cluster")};
    for (const char* prog : {"gamv", "ik3d", "bivplt", "sasim", "sisim_gs", "kt3d", "pfsim"}) {
        INFO(prog);
        auto op = gwtest::op(prog);
        REQUIRE(op.bindings.data);
        REQUIRE(op.bindings.data->trim);
        auto b = Binder{}.bind(op, ctx, p, json::object(), {});
        REQUIRE(b.has_value());
        const auto& f = *op.bindings.data->trim;
        CHECK(b->values_json[f[0]].get<double>() == -1.0e21);
        CHECK(b->values_json[f[1]].get<double>() == 1.0e21);
    }
}

TEST_CASE("D-04: gamv lag il is centred on (il - 2) * xlag; the zero bin is lag 2", "[gslib][import][D-04]") {
    const fs::path dir = gwtest::oracle_dir() / "gamv_2d";
    auto setup = imp::gamv_setup(par_values("gamv", dir / "gamv.par"));
    REQUIRE(setup.has_value());
    setup->variable_names = {"Primary", "Secondary"};
    auto ev = imp::gamv(dir / "gamv.out", *setup);
    REQUIRE(ev.has_value());
    CHECK(ev->bin_layout == BinLayout::CentredOnMultiples);
    CHECK_FALSE(ev->standardized);   // the fixture has isill 0
    const auto& omni = ev->curves[0];
    REQUIRE(omni.lags.size() >= 3);
    // GSLIB lag 2 (mean distance 1.0 < xltol 1.25) is the zero bin; lag 3 (≈ 2.5) is centred on xlag.
    CHECK(omni.lags[0].lag_center == 0.0);
    CHECK(is_zero_lag(omni.lags[0]));
    CHECK(omni.lags[1].lag_center == Approx(2.5));
    CHECK(std::abs(omni.lags[1].mean_distance - omni.lags[1].lag_center) < 1.25);
    for (std::size_t k = 1; k < omni.lags.size(); ++k) CHECK_FALSE(is_zero_lag(omni.lags[k]));
    CHECK_FALSE(ev->curves[45].categorical);   // ivtype 9: continuous indicator

    json v = par_values("gamv", dir / "gamv.par");
    v["isill"] = 1;
    auto st = imp::gamv_setup(v);
    REQUIRE(st.has_value());
    st->variable_names = setup->variable_names;
    auto evs = imp::gamv(dir / "gamv.out", *st);
    REQUIRE(evs.has_value());
    CHECK(evs->standardized);
}

TEST_CASE("M2: gamv, gam and varmap default to unstandardised sills; varmap records isill", "[gslib][M2]") {
    for (const char* prog : {"gamv", "gam", "varmap", "newvarmap"}) {
        INFO(prog);
        auto op = gwtest::op(prog);
        CHECK(default_values(op)["isill"] == 0);
    }
    const fs::path dir = gwtest::oracle_dir() / "varmap_2d_scattered";
    json v = par_values("varmap", dir / "varmap.par");
    v["isill"] = 1;
    auto vs = imp::varmap_setup(v);
    REQUIRE(vs.has_value());
    CHECK(vs->standardized);
    fs::path out;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.path().extension() == ".out") out = e.path();
    REQUIRE_FALSE(out.empty());
    auto maps = imp::varmap(out, *vs);
    REQUIRE(maps.has_value());
    CHECK(maps->front().standardized);
    // M4/D-06: the map records its request (one-lag cells, nxlag per half axis).
    CHECK(maps->front().lag_spacing == vs->dxlag);
    CHECK(maps->front().nlags == vs->nxlag);
    CHECK(maps->front().lag_grid.nx == 2 * vs->nxlag + 1);
}

TEST_CASE("H1: the gam importer turns grid steps into directions and keeps pair counts", "[gslib][import][H1]") {
    json v = {{"nlag", 3},
              {"xsiz", 2.0},
              {"ysiz", 2.0},
              {"zsiz", 1.0},
              {"isill", 0},
              {"directions", {{{"ixd", 1}, {"iyd", 0}, {"izd", 0}}, {{"ixd", 0}, {"iyd", 1}, {"izd", 0}}}},
              {"variograms", {{{"tailVar", 1}, {"headVar", 1}, {"variogramType", 1}}}}};
    auto setup = imp::gam_setup(v);
    REQUIRE(setup.has_value());
    setup->variable_names = {"realizations"};
    const std::string text =
        "Semivariogram           tail:value        head:value        direction  1\n"
        "   1        2.000      0.50000      380        1.00000        2.00000\n"
        "   2        4.000      1.50000      360        1.00000        2.00000\n"
        "   3        6.000      2.50000        0        0.00000        0.00000\n"
        "Semivariogram           tail:value        head:value        direction  2\n"
        "   1        2.000      0.25000      380        1.00000        1.00000\n"
        "   2        4.000      0.75000      360        1.00000        1.00000\n"
        "   3        6.000      1.25000      340        1.00000        1.00000\n";
    auto ev = imp::gam_text(text, *setup);
    REQUIRE(ev.has_value());
    CHECK(ev->engine == ExperimentalVariogram::Engine::GslibGam);
    CHECK(ev->bin_layout == BinLayout::GridSteps);
    CHECK(ev->lag_spacing == 2.0);
    CHECK(ev->nlags == 3);
    REQUIRE(ev->curves.size() == 2);
    const auto& east = ev->curves[0];
    const auto& north = ev->curves[1];
    CHECK(east.dir.azimuth == Approx(90.0));
    CHECK(east.dir.az_tol == 0.0);   // an exact grid step, not an "omnidirectional" cone
    CHECK(north.dir.azimuth == Approx(0.0));
    CHECK(east.head == "realizations");
    REQUIRE(east.lags.size() == 2);   // the empty lag is dropped
    CHECK(east.lags[0].pairs == 380);  // not halved
    CHECK(east.lags[0].lag_center == 2.0);
    CHECK(east.lags[1].lag_center == 4.0);
    CHECK(east.lags[0].tail_mean == 1.0);
    CHECK(east.lags[0].head_mean == 2.0);
    for (const auto& b : north.lags) CHECK_FALSE(is_zero_lag(b));
    CHECK(north.lags[2].mean_distance == 6.0);

    // Wrong block count and a (0,0,0) step are refused.
    CHECK_FALSE(imp::gam_text(text.substr(0, text.find("Semivariogram", 10)), *setup).has_value());
    json zero = v;
    zero["directions"] = {{{"ixd", 0}, {"iyd", 0}, {"izd", 0}}};
    CHECK_FALSE(imp::gam_setup(zero).has_value());

    // The gam schema imports with this importer and can read a project GridStack.
    auto op = gwtest::op("gam");
    CHECK(output_of(op, OutputKind::ExperimentalGridded) != nullptr);
    CHECK(output_of(op, OutputKind::Experimental) == nullptr);
    REQUIRE(op.bindings.realizations);
    CHECK(op.bindings.realizations->file == "datafl");
}

TEST_CASE("H1: gam takes the file and the grid geometry from a GridStack", "[gslib][binder][H1]") {
    const fs::path dir = gwtest::work_dir("gam_binder");
    GridDef g;
    g.nx = 5;
    g.ny = 4;
    g.xsiz = 2.0;
    g.ysiz = 3.0;
    g.xmn = 1.0;
    g.ymn = 1.5;
    auto st = GridStack::create(g, 2, dir / "s.gwgrid");
    REQUIRE(st.has_value());
    for (std::int64_t r = 0; r < 2; ++r) REQUIRE(st->write(r, std::vector<float>(20, 1.0f)).has_value());
    Project p;
    GridDef other = gwtest::cluster_grid();   // an active grid of another size must not win
    BindingContext ctx;
    ctx.grid = Ref<GridDef>{gwtest::add(p, other, "grid")};
    ctx.realizations_input = Ref<GridStack>{gwtest::add(p, std::move(*st), "sgsim")};
    auto b = Binder{}.bind(gwtest::op("gam"), ctx, p, json::object(), {});
    REQUIRE(b.has_value());
    CHECK(b->runnable());
    REQUIRE(b->realizations_export);
    CHECK(b->values_json["datafl"] == "realiz.dat");
    CHECK(b->values_json["nx"] == 5);
    CHECK(b->values_json["ny"] == 4);
    CHECK(b->values_json["xsiz"] == 2.0);
    CHECK(b->values_json["ysiz"] == 3.0);
    CHECK(b->values_json["xmn"] == 1.0);
    // Without a stack the active grid is used.
    ctx.realizations_input.reset();
    auto b2 = Binder{}.bind(gwtest::op("gam"), ctx, p, json::object(), {});
    REQUIRE(b2.has_value());
    CHECK(b2->values_json["nx"] == other.nx);
}

TEST_CASE("H2: kt3d koption=1 output becomes a CrossValidation with exact true values", "[gslib][import][H2]") {
    const Dataset ds = gwtest::cluster_dataset();
    const Column* prim = ds.column("Primary");
    REQUIRE(prim);
    auto cv = imp::cross_validation(gwtest::oracle_dir() / "kt3d_2d_xval" / "kt3d.out", prim->values);
    REQUIRE(cv.has_value());
    REQUIRE(cv->rows.size() == 140);
    CHECK(cv->rows[0] == 0);
    CHECK(cv->true_value[0] == prim->values[0]);
    CHECK(cv->estimate[0] == Approx(0.510));
    CHECK(cv->variance[0] == Approx(33.737));
    CrossValidation again = *cv;
    summarize(again);
    CHECK(cv->mean_squared_error == again.mean_squared_error);
    CHECK(cv->mean_error != 0.0);

    // -999 (not estimated) and Fortran overflow are NaN; rows without a datum are skipped.
    const std::string text =
        "KT3D ESTIMATES\n7\nX\nY\nZ\nTrue\nEstimate\nEstimationVariance\nError: est-true\n"
        "1.0 2.0 0.0 1.5 1.25 0.5 -0.25\n"
        "3.0 4.0 0.0 ************ 2.0 0.7 ************\n"
        "5.0 6.0 0.0 2.0 -999.000 -999.000 -999.000\n";
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto c2 = imp::cross_validation_text(text, {1.5, nan, 2.0});
    REQUIRE(c2.has_value());
    REQUIRE(c2->rows == std::vector<std::size_t>{0, 2});
    CHECK(c2->estimate[0] == 1.25);
    CHECK(std::isnan(c2->estimate[1]));
    CHECK(c2->mean_error == Approx(-0.25));
    CHECK_FALSE(imp::cross_validation_text(text, {1.5, 2.0}).has_value());   // row count must match

    auto op = gwtest::op("kt3d");
    const OutputBinding* o = output_of(op, OutputKind::CrossValidation);
    REQUIRE(o);
    CHECK(o->when == "koption==1");
}

TEST_CASE("M9: kriging grid outputs carry the native band names", "[gslib][roles][M9]") {
    for (const char* prog : {"kt3d", "kb2d", "cokb3d", "newcokb3d"}) {
        INFO(prog);
        const auto op = gwtest::op(prog);
        const OutputBinding* o = output_of(op, OutputKind::Grid);
        REQUIRE(o);
        CHECK(o->bands == std::vector<std::string>{"estimate", "variance"});
    }
    auto ok = parse_bindings(json::parse(R"({"outputs": [{"field": "o", "kind": "grid", "bands": ["a", "b"]}]})"));
    REQUIRE(ok.has_value());
    CHECK(encode_bindings(*ok)["outputs"][0]["bands"] == json::array({"a", "b"}));
    CHECK_FALSE(parse_bindings(json::parse(R"({"outputs": [{"field": "o", "kind": "points", "bands": ["a"]}]})")));
    CHECK_FALSE(parse_bindings(json::parse(R"({"outputs": [{"field": "o", "kind": "grid", "bands": [""]}]})")));
    CHECK(output_kind_from_name("experimental_gridded") == OutputKind::ExperimentalGridded);
    CHECK(output_kind_from_name("cross_validation") == OutputKind::CrossValidation);
    CHECK(output_kind_name(OutputKind::CrossValidation) == "cross_validation");
}

TEST_CASE("D-07: declus and nscore write -999 for trimmed rows; it is imported as NaN", "[gslib][D-07]") {
    for (const char* prog : {"declus", "nscore"}) {
        INFO(prog);
        const auto op = gwtest::op(prog);
        const OutputBinding* o = output_of(op, OutputKind::Points);
        REQUIRE(o);
        REQUIRE(o->unest);
        CHECK(*o->unest == -999.0);
    }
    const fs::path dir = gwtest::work_dir("declus_unest");
    {
        std::ofstream out(dir / "declus.out");
        out << "DECLUS\n4\nX\nY\nv\nDeclustering Weight\n1 2 3 1.25\n2 3 -1 -999.0\n";
    }
    auto cols = imp::points(dir / "declus.out", {"X", "Y", "v"}, 2, -999.0);
    REQUIRE(cols.has_value());
    REQUIRE(cols->columns.size() == 1);
    CHECK(cols->columns[0].values[0] == 1.25);
    CHECK(std::isnan(cols->columns[0].values[1]));
}

TEST_CASE("D-17: a .trn table reads back exactly", "[gslib][import][D-17]") {
    TransformTable t;
    t.table = {{0.1, -1.0 / 3.0}, {2.0 / 3.0, 0.0}, {99999.123456789, 2.5758293035489}};
    const fs::path dir = gwtest::work_dir("trn_exact");
    REQUIRE(imp::write_trn(dir / "t.trn", t).has_value());
    auto back = imp::trn(dir / "t.trn");
    REQUIRE(back.has_value());
    CHECK(back->table == t.table);
}
