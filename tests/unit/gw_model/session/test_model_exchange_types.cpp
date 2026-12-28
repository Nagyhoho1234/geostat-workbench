// Integration review fixes in the gw_model data types (fix/a-gslib-exchange):
//   D-04  ExperimentalVariogram::bin_layout, is_zero_lag, stored in .gwproj
//   M2    ExperimentalVariogram / VariogramMap::standardized, stored in .gwproj
//   D-05  indicator_code (cdf convention), DirectionalCurve::categorical
//   H2    summarize(CrossValidation): the one summary definition
//   D-17  GeoEAS text round trip is exact
#include "test_support.hpp"

#include "gw/model/experimental.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/persistence.hpp"
#include "gw/model/project.hpp"
#include "gw/model/results.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

using namespace gw;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

template <class T>
T round_trip(const T& value) {
    Project p;
    const ObjectId id = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, id, ObjectValue{value}, "x")).has_value());
    const nlohmann::json j = persistence::encode_object(*p.info(id), *p.find(id));
    auto back = persistence::decode_object(j, persistence::Layout{fs::temp_directory_path()});
    REQUIRE(back.has_value());
    const T* t = std::get_if<T>(&back->second);
    REQUIRE(t != nullptr);
    return *t;
}

}  // namespace

TEST_CASE("ExperimentalVariogram bin layout and standardisation are stored", "[model][experimental][D-04][M2]") {
    ExperimentalVariogram ev;
    ev.engine = ExperimentalVariogram::Engine::GslibGam;
    ev.bin_layout = BinLayout::GridSteps;
    ev.standardized = true;
    DirectionalCurve c;
    c.est = Estimator::Indicator;
    c.cutoff = 0.5;
    c.categorical = true;
    c.lags.push_back(LagBin{2.0, 2.0, 10, 10.0, 0.25, 0.5, 0.5, 0.0, 0.0});
    ev.curves.push_back(c);
    const auto back = round_trip(ev);
    CHECK(back.bin_layout == BinLayout::GridSteps);
    CHECK(back.standardized);
    REQUIRE(back.curves.size() == 1);
    CHECK(back.curves[0].categorical);

    VariogramMap m;
    m.standardized = true;
    m.lag_spacing = 5.0;
    m.nlags = 7;
    m.lag_grid.nx = m.lag_grid.ny = 1;
    m.values = {0.5};
    m.pairs = {3};
    const auto mb = round_trip(m);
    CHECK(mb.standardized);
    CHECK(mb.lag_spacing == 5.0);   // M4/D-06: the nominal request is stored
    CHECK(mb.nlags == 7);
}

TEST_CASE("objects saved without bin_layout get their engine's layout", "[model][experimental][D-04]") {
    using E = ExperimentalVariogram::Engine;
    CHECK(default_bin_layout(E::Directional) == BinLayout::CentredOnMultiples);
    CHECK(default_bin_layout(E::GslibGamv) == BinLayout::CentredOnMultiples);
    CHECK(default_bin_layout(E::PolarGrid) == BinLayout::HalfOpenFromZero);
    CHECK(default_bin_layout(E::Gridded) == BinLayout::GridSteps);
    CHECK(default_bin_layout(E::GslibGam) == BinLayout::GridSteps);

    ExperimentalVariogram ev;
    ev.engine = E::PolarGrid;
    Project p;
    const ObjectId id = ObjectId::generate();
    REQUIRE(p.execute(add_object(p, id, ObjectValue{ev}, "old")).has_value());
    nlohmann::json j = persistence::encode_object(*p.info(id), *p.find(id));
    j["payload"].erase("bin_layout");
    j["payload"].erase("standardized");
    auto back = persistence::decode_object(j, persistence::Layout{fs::temp_directory_path()});
    REQUIRE(back.has_value());
    const auto& e = std::get<ExperimentalVariogram>(back->second);
    CHECK(e.bin_layout == BinLayout::HalfOpenFromZero);
    CHECK_FALSE(e.standardized);
}

TEST_CASE("is_zero_lag marks only the bin centred on h = 0", "[model][experimental][D-04]") {
    LagBin b;
    b.lag_center = 0.0;
    CHECK(is_zero_lag(b));
    b.lag_center = 10.0;
    CHECK_FALSE(is_zero_lag(b));
    b.lag_center = 0.5;   // first half-open bin of the polar layout: not a zero lag
    CHECK_FALSE(is_zero_lag(b));
}

TEST_CASE("indicator_code is the GSLIB cdf indicator: a tie counts as below", "[model][indicator][D-05]") {
    CHECK(indicator_code(0.04, 0.05) == 1.0);
    CHECK(indicator_code(0.05, 0.05) == 1.0);   // detection-limit values sit at the cutoff
    CHECK(indicator_code(0.06, 0.05) == 0.0);
}

TEST_CASE("summarize: ME, MSE, MSSE and r over the estimated points", "[model][crossval][H2]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CrossValidation cv;
    cv.true_value = {1.0, 2.0, 3.0, 4.0};
    cv.estimate = {1.5, 2.0, nan, 3.0};
    cv.variance = {0.5, 1.0, 1.0, 0.0};   // var <= 0 adds 0 to MSSE
    summarize(cv);
    CHECK(cv.mean_error == Approx((0.5 + 0.0 - 1.0) / 3.0));
    CHECK(cv.mean_squared_error == Approx((0.25 + 0.0 + 1.0) / 3.0));
    CHECK(cv.mean_standardized_squared_error == Approx((0.25 / 0.5) / 3.0));
    // r of (1,2,4) and (1.5,2,3)
    const double mt = 7.0 / 3.0, me = 6.5 / 3.0;
    double cte = 0, ctt = 0, cee = 0;
    const double t[3] = {1, 2, 4}, e[3] = {1.5, 2, 3};
    for (int i = 0; i < 3; ++i) {
        cte += (t[i] - mt) * (e[i] - me);
        ctt += (t[i] - mt) * (t[i] - mt);
        cee += (e[i] - me) * (e[i] - me);
    }
    CHECK(cv.correlation == Approx(cte / std::sqrt(ctt * cee)));

    CrossValidation none;
    none.true_value = {1.0};
    none.estimate = {nan};
    summarize(none);
    CHECK(none.mean_error == 0.0);
    CHECK(none.correlation == 0.0);
}

TEST_CASE("GeoEAS export reads back as the same doubles (D-17)", "[geoeas][D-17]") {
    geoeas::Table t;
    t.title = "precision";
    t.names = {"X", "v"};
    t.columns = {{99999.123456, 456789.0123456789, 0.1}, {1.0 / 3.0, -2.5e-7, std::nan("")}};
    geoeas::WriteOptions wo;
    wo.unest = -999.0;
    const std::string text = geoeas::format(t, wo);
    geoeas::ReadOptions ro;
    ro.unest = {-999.0};
    auto back = geoeas::parse(text, ro);
    REQUIRE(back.has_value());
    for (std::size_t c = 0; c < 2; ++c)
        for (std::size_t r = 0; r < 3; ++r) {
            if (std::isnan(t.columns[c][r])) CHECK(std::isnan(back->columns[c][r]));
            else CHECK(back->columns[c][r] == t.columns[c][r]);
        }
    CHECK(text.find("0.10000000000000001") == std::string::npos);   // shortest form
}

TEST_CASE("GridDef::from_gs2d inverts to_gs2d for a profile grid and keeps zmn (D-10)", "[grid][D-10]") {
    GridDef d;
    d.nx = 1;
    d.ny = 7;
    d.xmn = 100.0;
    d.ymn = 50.0;
    d.xsiz = 5.0;
    d.ysiz = 2.5;
    d.zmn = 12.0;
    auto g = d.to_gs2d();
    REQUIRE(g.has_value());
    CHECK(GridDef::from_gs2d(*g).xsiz == 1.0);   // the old overload cannot know the spacing
    CHECK(GridDef::from_gs2d(*g, d.xsiz, d.ysiz, d.zmn) == d);
}
