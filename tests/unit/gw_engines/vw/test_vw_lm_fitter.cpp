// Unit tests of vw.lm (VarioWin Levenberg–Marquardt behind IVariogramFitter).
// The C3 VarioWin converters are WS5's; until they are merged the tests
// install a local implementation of §3.4.2 (vw_test_support.cpp).
#include "vw_test_support.hpp"

#include "vw_adapters.hpp"

#include "gw/engines/services.hpp"
#include "vw/types/experimental_variogram.hpp"
#include "vw/types/variogram_model.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
using namespace gw::engines;
using Catch::Approx;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::unique_ptr<IVariogramFitter> lm() {
    test_vw::install_variowin_converter_stub();
    ServiceRegistry r;
    register_vw_services(r);
    return r.create<IVariogramFitter>(ids::kLevenbergMarquardt);
}

// Synthetic experimental curve sampled from a VarioWin model (exact values).
DirectionalCurve curve_from(const ::vw::VariogramModel& m, double azimuth, double dip, int nlags, double step) {
    DirectionalCurve c;
    c.dir.azimuth = azimuth;
    c.dir.az_tol = 22.5;
    c.dir.dip = dip;
    c.est = Estimator::Semivariogram;
    c.head = c.tail = "v";
    const double math = (90.0 - azimuth) * kPi / 180.0;
    const double d = dip * kPi / 180.0;
    for (int k = 1; k <= nlags; ++k) {
        const double h = k * step;
        LagBin l;
        l.lag_center = h;
        l.mean_distance = h;
        l.pairs = 100;
        l.weight_sum = 100;
        l.value = m.evaluate(h * std::cos(d) * std::cos(math), h * std::cos(d) * std::sin(math), h * std::sin(d));
        c.lags.push_back(l);
    }
    return c;
}

::vw::VariogramModel truth_iso() {
    ::vw::VariogramModel m;
    m.setNugget(0.2);
    m.addStructure({::vw::ModelType::Spherical, 1.0, 30.0, 30.0, 0.0});
    return m;
}

VariogramModel start_iso() {
    VariogramModel s;
    s.nugget_micro = 0.1;
    Structure st;
    st.type = StructureType::Spherical;
    st.sill = 0.7;
    st.length = 20.0;
    s.structures.push_back(st);
    return s;
}

}  // namespace

TEST_CASE("vw.lm fits a single direction (autoFitUnivariate)", "[vw][lm]") {
    ExperimentalVariogram ev;
    ev.curves.push_back(curve_from(truth_iso(), 0.0, 0.0, 15, 3.0));
    JobContext ctx;
    auto r = lm()->fit(ev, start_iso(), FitSpec{}, ctx);
    REQUIRE(r);
    CHECK(r->converged);
    CHECK(r->model.nugget_micro == Approx(0.2).epsilon(1e-3));
    REQUIRE(r->model.structures.size() == 1);
    CHECK(r->model.structures[0].sill == Approx(1.0).epsilon(1e-3));
    CHECK(r->model.structures[0].length == Approx(30.0).epsilon(1e-3));
    CHECK(r->objective < 1e-6);
    bool noted = false;
    for (const auto& n : r->notes) noted = noted || n.find("one direction") != std::string::npos;
    CHECK(noted);
}

TEST_CASE("vw.lm fits a 2D anisotropic model from three directions", "[vw][lm]") {
    ::vw::VariogramModel truth;
    truth.setNugget(0.1);
    // major axis at azimuth 30 (math 60), ranges 40 / 20
    truth.addStructure({::vw::ModelType::Exponential, 1.0, 40.0, 20.0, 60.0});
    ExperimentalVariogram ev;
    for (double az : {0.0, 30.0, 75.0, 120.0}) ev.curves.push_back(curve_from(truth, az, 0.0, 12, 4.0));
    VariogramModel start;
    start.nugget_micro = 0.05;
    Structure st;
    st.type = StructureType::Exponential;
    st.sill = 0.8;
    st.length = 10.0;
    st.aniso.azimuth = 20.0;
    st.aniso.anis1 = 0.7;
    start.structures.push_back(st);
    FitSpec spec;
    spec.fix_angles = false;
    JobContext ctx;
    auto r = lm()->fit(ev, start, spec, ctx);
    REQUIRE(r);
    const auto& s = r->model.structures[0];
    CHECK(r->model.nugget_micro == Approx(0.1).margin(5e-3));
    CHECK(s.sill == Approx(1.0).epsilon(1e-2));
    CHECK(3.0 * s.length == Approx(40.0).epsilon(1e-2));
    CHECK(s.aniso.anis1 == Approx(0.5).epsilon(1e-2));
    CHECK(std::fmod(s.aniso.azimuth + 180.0, 180.0) == Approx(30.0).margin(0.5));
    CHECK(s.aniso.anis2 > 0.0);   // vertical range restored from the start model
}

TEST_CASE("vw.lm fits 3D ranges with fixed angles from dipping directions", "[vw][lm]") {
    ::vw::VariogramModel truth;
    truth.setNugget(0.0);
    ::vw::NestedStructure s{::vw::ModelType::Spherical, 2.0, 50.0, 25.0, 90.0};
    s.rangeVert = 10.0;
    truth.addStructure(s);
    ExperimentalVariogram ev;
    ev.curves.push_back(curve_from(truth, 0.0, 0.0, 12, 5.0));
    ev.curves.push_back(curve_from(truth, 90.0, 0.0, 12, 3.0));
    ev.curves.push_back(curve_from(truth, 0.0, 90.0, 12, 1.0));
    ev.curves.push_back(curve_from(truth, 45.0, 30.0, 12, 2.0));
    VariogramModel start;
    Structure st;
    st.sill = 1.5;
    st.length = 40.0;
    st.aniso.azimuth = 0.0;   // = VarioWin angleDeg 90
    st.aniso.anis1 = 0.8;
    st.aniso.anis2 = 0.5;
    start.structures.push_back(st);
    JobContext ctx;
    auto r = lm()->fit(ev, start, FitSpec{}, ctx);
    REQUIRE(r);
    const auto& f = r->model.structures[0];
    CHECK(f.sill == Approx(2.0).epsilon(1e-3));
    CHECK(f.length == Approx(50.0).epsilon(1e-3));
    CHECK(f.aniso.anis1 == Approx(0.5).epsilon(1e-3));
    CHECK(f.aniso.anis2 == Approx(0.2).epsilon(1e-3));
    CHECK(f.aniso.azimuth == Approx(0.0).margin(1e-9));
}

TEST_CASE("vw.lm refusals and input errors", "[vw][lm]") {
    ExperimentalVariogram ev;
    ev.curves.push_back(curve_from(truth_iso(), 0.0, 0.0, 10, 3.0));
    JobContext ctx;
    auto fitter = lm();

    auto with_error_nugget = start_iso();
    with_error_nugget.nugget_error = 0.1;
    auto r1 = fitter->fit(ev, with_error_nugget, FitSpec{}, ctx);
    REQUIRE_FALSE(r1);
    CHECK(detail_code(r1.error()) == convention::kErrorNugget);

    auto cubic = start_iso();
    cubic.structures[0].type = StructureType::Cubic;
    auto r2 = fitter->fit(ev, cubic, FitSpec{}, ctx);
    REQUIRE_FALSE(r2);
    CHECK(detail_code(r2.error()) == convention::kUnsupportedType);

    FitSpec bad;
    bad.curves = {3};
    CHECK_FALSE(fitter->fit(ev, start_iso(), bad, ctx));

    ExperimentalVariogram empty;
    CHECK_FALSE(fitter->fit(empty, start_iso(), FitSpec{}, ctx));

    ExperimentalVariogram dipping;   // 3D needs >= 3 directions
    dipping.curves.push_back(curve_from(truth_iso(), 0.0, 30.0, 10, 3.0));
    CHECK_FALSE(fitter->fit(dipping, start_iso(), FitSpec{}, ctx));

    JobContext cancelled;
    cancelled.request_cancel();
    auto r3 = fitter->fit(ev, start_iso(), FitSpec{}, cancelled);
    REQUIRE_FALSE(r3);
    CHECK(r3.error().code == ErrorCode::Cancelled);
}

TEST_CASE("vw.lm without WS5 converters reports not implemented", "[vw][lm]") {
    auto& c = vw_adapters::variowin_converters();
    const auto saved = c;
    c = vw_adapters::VariowinConverters{};   // the C3 functions (stubs until WS5 merges)
    ExperimentalVariogram ev;
    ev.curves.push_back(curve_from(truth_iso(), 0.0, 0.0, 10, 3.0));
    ServiceRegistry r;
    register_vw_services(r);
    JobContext ctx;
    auto res = r.create<IVariogramFitter>(ids::kLevenbergMarquardt)->fit(ev, start_iso(), FitSpec{}, ctx);
    c = saved;
    if (!res) {
        CHECK(detail_code(res.error()) == kNotImplemented);
    } else {
        SUCCEED("WS5 converters are linked");
    }
}
