// Regression tests of the Neon review fix round n2 (docs/review/neon-verdicts.md),
// variogram-model part of gw_model: GSLIB/VarioWin conventions, LMC check,
// model curves and the structure functions.
#include "gw/model/convention/convert.hpp"
#include "gw/model/model_curve.hpp"
#include "gw/model/variogram.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

using namespace gw;
using Catch::Approx;

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Structure sph(double sill, double a, double az = 0.0, double anis1 = 1.0, double anis2 = 1.0) {
    Structure s;
    s.type = StructureType::Spherical;
    s.sill = sill;
    s.length = a;
    s.aniso.azimuth = az;
    s.aniso.anis1 = anis1;
    s.aniso.anis2 = anis2;
    return s;
}
}  // namespace

TEST_CASE("N-44: a pure-nugget model converts to GSLIB with one zero structure", "[neon][n2][convert]") {
    VariogramModel m;
    m.nugget_micro = 0.7;
    auto r = convention::to_gslib(m);
    REQUIRE(r);
    REQUIRE(r->value.structures.size() == 1);
    CHECK(r->value.c0 == 0.7);
    CHECK(r->value.structures[0].cc == 0.0);
    // Round trip evaluates to the same model: γ = c0 for h > 0.
    auto back = convention::from_gslib(r->value);
    REQUIRE(back);
    CHECK(back->value.gamma(10.0, 0.0, 0.0) == Approx(0.7));
    CHECK(back->value.gamma(0.0, 0.0, 0.0) == 0.0);
}

TEST_CASE("N-72: VarioWin structures with NaN minor/vertical ranges are refused", "[neon][n2][convert]") {
    convention::VarioWinModel v;
    v.nugget = 0.1;
    convention::VarioWinStructure s;
    s.sill = 1.0;
    s.range_major = 30.0;
    s.range_minor = 20.0;
    s.range_vert = 10.0;
    v.structures = {s};
    REQUIRE(convention::from_variowin(v));
    v.structures[0].range_minor = kNaN;
    CHECK_FALSE(convention::from_variowin(v));
    v.structures[0].range_minor = 20.0;
    v.structures[0].range_vert = std::numeric_limits<double>::infinity();
    CHECK_FALSE(convention::from_variowin(v));
    // A 2D VarioWin model does not read range_vert.
    v.vertical_defined = false;
    CHECK(convention::from_variowin(v));
}

TEST_CASE("N-73: an isotropic cross structure at another azimuth is the same basic structure",
          "[neon][n2][lmc]") {
    // Direct models at az 0, cross model at az 90, all isotropic: B = [[1, .5], [.5, 1]] is PSD.
    CoregionalizationModel lmc;
    lmc.variables = {"a", "b"};
    VariogramModel aa, bb, ab;
    aa.structures = {sph(1.0, 50.0, 0.0)};
    bb.structures = {sph(1.0, 50.0, 0.0)};
    ab.structures = {sph(0.5, 50.0, 90.0)};
    lmc.models = {{aa, ab}, {bb}};
    CHECK(lmc.check_positive_semidefinite());
    // An anisotropic cross structure at another azimuth really is a different structure.
    aa.structures = {sph(1.0, 50.0, 0.0, 0.5)};
    bb.structures = {sph(1.0, 50.0, 0.0, 0.5)};
    ab.structures = {sph(0.5, 50.0, 90.0, 0.5)};
    lmc.models = {{aa, ab}, {bb}};
    CHECK_FALSE(lmc.check_positive_semidefinite());
    // The same ellipse written two ways (az 0 anis 0.5 vs az 90 with the axes swapped:
    // length 25 along az 90 with anis1 2 is not allowed, so use az 180 = az 0).
    ab.structures = {sph(0.5, 50.0, 180.0, 0.5)};
    lmc.models = {{aa, ab}, {bb}};
    CHECK(lmc.check_positive_semidefinite());
}

TEST_CASE("N-46: model curves under GridSteps use each curve's own step", "[neon][n2][model_curve]") {
    VariogramModel m;
    m.structures = {sph(1.0, 20.0)};
    ExperimentalVariogram ev;
    ev.bin_layout = BinLayout::GridSteps;
    ev.lag_spacing = 1.0;   // the first curve's step
    ev.nlags = 4;
    DirectionalCurve cx, cz;
    cx.dir.azimuth = 90.0;
    cx.dir.az_tol = 0.0;
    cz.dir.dip = 90.0;
    cz.dir.dip_tol = 0.0;
    cz.dir.az_tol = 0.0;
    for (int k = 1; k <= 4; ++k) {
        LagBin b;
        b.lag_center = b.mean_distance = 1.0 * k;
        cx.lags.push_back(b);
        b.lag_center = b.mean_distance = 2.5 * k;   // z step 2.5
        cz.lags.push_back(b);
    }
    ev.curves = {cx, cz};
    const auto mc = model_curves_like(m, ev);
    REQUIRE(mc.size() == 2);
    REQUIRE(mc[1].lags.size() == 4);
    for (int k = 0; k < 4; ++k) {
        CHECK(mc[1].lags[static_cast<std::size_t>(k)].lag_center == Approx(2.5 * (k + 1)));
        const double h = 2.5 * (k + 1) / 20.0;
        CHECK(mc[1].lags[static_cast<std::size_t>(k)].value == Approx(1.5 * h - 0.5 * h * h * h));
    }
    CHECK(mc[0].lags[3].lag_center == Approx(4.0));
}

TEST_CASE("N-74: a NaN lag gives NaN, not the nugget", "[neon][n2][variogram]") {
    VariogramModel m;
    m.nugget_micro = 0.2;
    m.structures = {sph(1.0, 20.0)};
    CHECK(std::isnan(m.gamma(kNaN, 0.0, 0.0)));
    CHECK(m.gamma(10.0, 0.0, 0.0) == Approx(0.2 + 1.5 * 0.5 - 0.5 * 0.125));
}
