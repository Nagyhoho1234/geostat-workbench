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
    // Review services M3: the error nugget is held (as gs.powell does), not refused.
    auto r1 = fitter->fit(ev, with_error_nugget, FitSpec{}, ctx);
    REQUIRE(r1);
    CHECK(r1->model.nugget_error == 0.1);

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

// Review services M3 / data D-11: vw.lm and gs.powell take the same input and
// return the same kind of model. Over a matrix of FitSpec options and start
// models, each fitter either refuses with gw.not_implemented or returns a model
// that honours the contract: types unchanged (fix_types), nugget_error,
// vertical_defined and notes kept, the nugget unchanged with fix_nugget, the
// angles unchanged with fix_angles.
TEST_CASE("fitter conformance: vw.lm and gs.powell honour or refuse the same FitSpec", "[vw][lm][conformance]") {
    ServiceRegistry reg;
    register_engine_services(reg);
    ::vw::VariogramModel truth;
    truth.setNugget(0.2);
    truth.addStructure({::vw::ModelType::Spherical, 1.0, 40.0, 20.0, 60.0});   // anisotropic, VarioWin angle 60
    ExperimentalVariogram omni_dir, three_dirs;
    {
        auto omni = curve_from(truth_iso(), 0.0, 0.0, 12, 3.0);
        omni.dir.az_tol = 90.0;
        omni_dir.curves = {omni, curve_from(truth, 30.0, 0.0, 12, 3.0)};
        for (double az : {0.0, 45.0, 90.0, 135.0}) three_dirs.curves.push_back(curve_from(truth, az, 0.0, 12, 3.0));
    }
    std::vector<VariogramModel> starts;
    {
        VariogramModel a = start_iso();   // 2D, with an error nugget
        a.nugget_error = 0.05;
        a.vertical_defined = false;
        a.notes = "start A";
        a.structures[0].aniso.azimuth = 30.0;
        a.structures[0].aniso.anis1 = 0.6;
        starts.push_back(a);
        VariogramModel b = start_iso();   // a Linear structure
        b.structures[0].type = StructureType::Linear;
        b.structures[0].length = 10.0;
        b.notes = "start B";
        starts.push_back(b);
    }
    int fitted = 0, refused = 0;
    for (const std::string_view id : {ids::kPowell, ids::kLevenbergMarquardt}) {
        auto fitter = reg.create<IVariogramFitter>(id);
        if (!fitter) continue;
        for (const auto* ev : {&omni_dir, &three_dirs})
            for (const auto& start : starts)
                for (int w = 0; w < 2; ++w)
                    for (int fix_nugget = 0; fix_nugget < 2; ++fix_nugget)
                        for (int fix_angles = 0; fix_angles < 2; ++fix_angles)
                            for (int fix_ratios = 0; fix_ratios < 2; ++fix_ratios) {
                                FitSpec spec;
                                spec.weighting = w ? FitSpec::Weighting::Equal : FitSpec::Weighting::Pairs;
                                spec.fix_nugget = fix_nugget;
                                spec.fix_angles = fix_angles;
                                spec.fix_anisotropy_ratios = fix_ratios;
                                JobContext ctx;
                                auto r = fitter->fit(*ev, start, spec, ctx);
                                INFO(std::string(id) << " curves " << ev->curves.size() << " start " << start.notes
                                                     << " w " << w << " fix_nugget " << fix_nugget << " fix_angles "
                                                     << fix_angles << " fix_ratios " << fix_ratios);
                                if (!r) {
                                    INFO(r.error().message << " " << r.error().detail);
                                    CHECK(detail_code(r.error()) == kNotImplemented);
                                    ++refused;
                                    continue;
                                }
                                ++fitted;
                                const VariogramModel& m = r->model;
                                REQUIRE(m.structures.size() == start.structures.size());
                                for (std::size_t i = 0; i < m.structures.size(); ++i) {
                                    CHECK(m.structures[i].type == start.structures[i].type);
                                    if (spec.fix_angles)
                                        CHECK(m.structures[i].aniso.azimuth == Approx(start.structures[i].aniso.azimuth));
                                    if (spec.fix_anisotropy_ratios)
                                        CHECK(m.structures[i].aniso.anis1 == Approx(start.structures[i].aniso.anis1));
                                }
                                CHECK(m.nugget_error == start.nugget_error);
                                CHECK(m.vertical_defined == start.vertical_defined);
                                CHECK(m.notes == start.notes);
                                if (spec.fix_nugget) CHECK(m.nugget_micro == start.nugget_micro);
                            }
    }
    CHECK(fitted > 0);
    CHECK(refused > 0);
}

TEST_CASE("vw.lm keeps the start model's 2D flag and refuses what it cannot fit", "[vw][lm][conformance]") {
    ExperimentalVariogram ev;
    ev.curves.push_back(curve_from(truth_iso(), 0.0, 0.0, 12, 3.0));
    VariogramModel start = start_iso();
    start.vertical_defined = false;
    JobContext ctx;
    auto r = lm()->fit(ev, start, FitSpec{}, ctx);
    REQUIRE(r);
    CHECK_FALSE(r->model.vertical_defined);
    FitSpec fixed;
    fixed.fix_nugget = true;
    auto refused = lm()->fit(ev, start, fixed, ctx);
    REQUIRE_FALSE(refused);
    CHECK(detail_code(refused.error()) == kNotImplemented);
    VariogramModel lin = start_iso();
    lin.structures[0].type = StructureType::Linear;
    lin.structures[0].length = 10.0;
    auto rl = lm()->fit(ev, lin, FitSpec{}, ctx);
    REQUIRE_FALSE(rl);
    CHECK(detail_code(rl.error()) == kNotImplemented);
    FitSpec may_change;
    may_change.fix_types = false;
    auto rp = lm()->fit(ev, lin, may_change, ctx);
    REQUIRE(rp);
    CHECK(rp->model.structures[0].type == StructureType::Power);
}

// Review data D-03: one VarioWin rule set. The vw_core overloads and the plain
// converters of gw_model (used by the .vwproj importer) give the same model.
TEST_CASE("D-03: VarioWin converters agree and round-trip", "[vw][convert][d03]") {
    ::vw::VariogramModel v;
    v.setNugget(0.3);
    ::vw::NestedStructure a{::vw::ModelType::Exponential, 1.2, 60.0, 30.0, 20.0};
    a.rangeVert = 0.0;   // non-positive: VarioWin's 3D evaluation is isotropic
    v.addStructure(a);
    v.addStructure({::vw::ModelType::Nugget, 2.0, 1.0, 1.0, 0.0});   // evaluated as 0 by VarioWin
    v.addStructure({::vw::ModelType::Spherical, 0.5, 100.0, 50.0, 45.0});
    convention::VarioWinModel plain;
    plain.nugget = 0.3;
    for (const auto& s : v.structures())
        plain.structures.push_back({s.type == ::vw::ModelType::Exponential ? convention::VarioWinStructure::Type::Exponential
                                    : s.type == ::vw::ModelType::Nugget    ? convention::VarioWinStructure::Type::Nugget
                                                                           : convention::VarioWinStructure::Type::Spherical,
                                    s.sill, s.rangeMajor, s.rangeMinor, s.rangeVert, s.angleDeg, s.ang2, s.ang3});
    auto from_vw = convention::from_variowin(v);
    auto from_plain = convention::from_variowin(plain);
    REQUIRE(from_vw);
    REQUIRE(from_plain);
    CHECK(from_vw->value == from_plain->value);
    CHECK(from_vw->value.nugget_micro == 0.3);   // the nugget-type structure is not added
    REQUIRE(from_vw->value.structures.size() == 2);
    CHECK(from_vw->value.structures[0].aniso.anis1 == 1.0);   // isotropic fallback
    CHECK(from_vw->notes.size() == from_plain->notes.size());

    // unified -> VarioWin -> unified is the identity for VarioWin's types; the 2D flag survives.
    VariogramModel m;
    m.nugget_micro = 0.1;
    m.vertical_defined = false;
    Structure s;
    s.type = StructureType::Gaussian;
    s.sill = 1.0;
    s.length = 25.0;
    s.aniso.azimuth = 30.0;
    s.aniso.anis1 = 0.4;
    m.structures = {s};
    auto to = convention::to_variowin(m);
    REQUIRE(to);
    CHECK_FALSE(to->value.vertical_defined);
    auto back = convention::from_variowin(to->value);
    REQUIRE(back);
    CHECK(back->value.vertical_defined == false);
    CHECK(back->value.structures[0].type == StructureType::Gaussian);
    CHECK(back->value.structures[0].length == Approx(25.0));
    CHECK(back->value.structures[0].aniso.azimuth == Approx(30.0));
    CHECK(back->value.structures[0].aniso.anis1 == Approx(0.4));
    ::vw::VariogramModel vv;
    REQUIRE(convention::to_variowin(m, vv));
    auto back_vw = convention::from_variowin(vv);
    REQUIRE(back_vw);
    CHECK(back_vw->value.structures[0].aniso.anis1 == Approx(0.4));
}
