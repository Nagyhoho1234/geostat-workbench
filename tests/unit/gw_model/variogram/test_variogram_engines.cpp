// VarioWin and Gridding Studio converters against the copied evaluators
// (docs/plan.md §3.4.2, §3.4.3, §3.5 rows 1–4).
#include "variogram_test_support.hpp"

#include "variogram_models.hpp"
#include "vw/types/variogram_model.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
using namespace gw::convention;
using gw::test::angle_diff;
using gw::test::rel_close;
using gw::test::Rng;
namespace gsg = gs::gridding;

namespace {

void expect_refused(const auto& result, std::string_view code) {
    REQUIRE_FALSE(result.has_value());
    CHECK(detail_code(result.error()) == code);
}

const std::vector<StructureType> kVwTypes = {StructureType::Spherical, StructureType::Exponential,
                                             StructureType::Gaussian, StructureType::Power};
const std::vector<StructureType> kGsTypes = {
    StructureType::Spherical, StructureType::Exponential,       StructureType::Gaussian,
    StructureType::Linear,    StructureType::Power,             StructureType::Logarithmic,
    StructureType::Quadratic, StructureType::RationalQuadratic, StructureType::Wave,
    StructureType::Cubic,     StructureType::Pentaspherical};

vw::VariogramModel random_vw(Rng& r) {
    vw::VariogramModel v;
    v.setNugget(r.coin(0.3) ? 0.0 : r.uniform(0, 2));
    const int n = r.integer(1, 4);
    for (int i = 0; i < n; ++i) {
        vw::NestedStructure s;
        s.type = r.pick(std::vector<vw::ModelType>{vw::ModelType::Spherical, vw::ModelType::Exponential,
                                                   vw::ModelType::Gaussian, vw::ModelType::Power});
        s.sill = r.uniform(0.01, 5);
        s.angleDeg = r.uniform(-180, 360);
        s.ang2 = r.coin(0.3) ? 0.0 : r.uniform(-89, 89);
        s.ang3 = r.coin(0.3) ? 0.0 : r.uniform(-180, 180);
        if (s.type == vw::ModelType::Power) {
            s.rangeMajor = r.uniform(0.05, 1.95);
            s.rangeMinor = s.rangeVert = s.rangeMajor;
        } else {
            s.rangeMajor = r.uniform(1, 300);
            s.rangeMinor = s.rangeMajor * r.uniform(0.1, 1.5);
            s.rangeVert = s.rangeMajor * r.uniform(0.05, 1.5);
        }
        v.addStructure(s);
    }
    return v;
}

gsg::VariogramModel random_gs(Rng& r) {
    gsg::VariogramModel g;
    g.nugget_error = r.coin(0.5) ? 0.0 : r.uniform(0, 1);
    g.nugget_micro = r.coin(0.5) ? 0.0 : r.uniform(0, 1);
    const int n = r.integer(1, 4);
    for (int i = 0; i < n; ++i) {
        gsg::VariogramComponent c;
        c.type = static_cast<gsg::VariogramModelType>(r.integer(1, 11));
        c.scale = r.uniform(0.01, 5);
        c.range = r.uniform(0.5, 200);
        c.power = r.uniform(0.05, 1.95);
        c.anisotropy.ratio = r.coin(0.2) ? 1.0 : r.uniform(1.0, 10.0);
        c.anisotropy.angle_degrees = r.uniform(-360, 360);
        g.components.push_back(c);
    }
    return g;
}

std::array<double, 3> lag_for(Rng& r, const VariogramModel& m, bool horizontal) {
    return gw::test::random_lag(r, m, horizontal);
}

}  // namespace

// ---------------------------------------------------------------- VarioWin --------
TEST_CASE("VarioWin -> unified: gamma equals vw::VariogramModel::evaluate", "[variogram][variowin][value]") {
    Rng rng(21);
    for (int k = 0; k < 3000; ++k) {
        const auto v = random_vw(rng);
        auto u = from_variowin(v);
        REQUIRE(u.has_value());
        for (int j = 0; j < 10; ++j) {
            const auto d = lag_for(rng, u->value, false);
            INFO("model " << k);
            REQUIRE(rel_close(u->value.gamma(d[0], d[1], d[2]), v.evaluate(d[0], d[1], d[2]), 1e-12));
        }
    }
}

TEST_CASE("unified -> VarioWin: vw evaluate equals gamma", "[variogram][variowin][value]") {
    Rng rng(22);
    for (int k = 0; k < 3000; ++k) {
        auto m = gw::test::random_model(rng, {StructureType::Spherical, StructureType::Exponential,
                                              StructureType::Gaussian, StructureType::Power,
                                              StructureType::Linear});
        for (auto& s : m.structures)
            if (s.type == StructureType::Power || s.type == StructureType::Linear) {
                s.aniso.anis1 = s.aniso.anis2 = 1.0;  // VarioWin power is isotropic
            }
        vw::VariogramModel v;
        auto r = to_variowin(m, v);
        REQUIRE(r.has_value());
        for (int j = 0; j < 10; ++j) {
            const auto d = lag_for(rng, m, false);
            INFO("model " << k);
            REQUIRE(rel_close(v.evaluate(d[0], d[1], d[2]), m.gamma(d[0], d[1], d[2]), 1e-12));
        }
    }
}

TEST_CASE("VarioWin parameter round trips (10,000 models each way)", "[variogram][variowin][property]") {
    Rng rng(23);
    for (int k = 0; k < 10000; ++k) {
        const auto v = random_vw(rng);
        auto u = from_variowin(v);
        REQUIRE(u.has_value());
        vw::VariogramModel b;
        REQUIRE(to_variowin(u->value, b).has_value());
        REQUIRE(b.nugget() == v.nugget());
        REQUIRE(b.structures().size() == v.structures().size());
        for (std::size_t i = 0; i < v.structures().size(); ++i) {
            const auto &x = v.structures()[i], &y = b.structures()[i];
            INFO("model " << k << " structure " << i);
            REQUIRE(x.type == y.type);
            REQUIRE(rel_close(x.sill, y.sill));
            REQUIRE(rel_close(x.rangeMajor, y.rangeMajor));
            REQUIRE(rel_close(x.rangeMinor, y.rangeMinor));
            REQUIRE(rel_close(x.rangeVert, y.rangeVert));
            REQUIRE(angle_diff(x.angleDeg, y.angleDeg) <= 1e-12 * 360);
            REQUIRE(x.ang2 == y.ang2);
            REQUIRE(x.ang3 == y.ang3);
        }
    }
    for (int k = 0; k < 10000; ++k) {
        auto m = gw::test::random_model(rng, kVwTypes);
        for (auto& s : m.structures)
            if (s.type == StructureType::Power) {
                s.length = 1.0;
                s.aniso.anis1 = s.aniso.anis2 = 1.0;
            }
        vw::VariogramModel v;
        REQUIRE(to_variowin(m, v).has_value());
        auto u = from_variowin(v);
        REQUIRE(u.has_value());
        const auto& b = u->value;
        REQUIRE(b.nugget_micro == m.nugget_micro);
        REQUIRE(b.structures.size() == m.structures.size());
        for (std::size_t i = 0; i < m.structures.size(); ++i) {
            const auto &x = m.structures[i], &y = b.structures[i];
            INFO("model " << k << " structure " << i);
            REQUIRE(x.type == y.type);
            REQUIRE(rel_close(x.sill, y.sill));
            REQUIRE(rel_close(x.length, y.length));
            if (x.type == StructureType::Power) REQUIRE(rel_close(x.power, y.power));
            REQUIRE(angle_diff(x.aniso.azimuth, y.aniso.azimuth) <= 1e-12 * 360);
            REQUIRE(x.aniso.dip == y.aniso.dip);
            REQUIRE(x.aniso.plunge == y.aniso.plunge);
            REQUIRE(rel_close(x.aniso.anis1, y.aniso.anis1));
            REQUIRE(rel_close(x.aniso.anis2, y.aniso.anis2));
        }
    }
}

TEST_CASE("VarioWin refusals and notes", "[variogram][variowin][refusal]") {
    VariogramModel base;
    base.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {}});
    vw::VariogramModel out;
    out.setNugget(9.0);
    for (auto t : {StructureType::Logarithmic, StructureType::Quadratic, StructureType::RationalQuadratic,
                   StructureType::Wave, StructureType::Cubic, StructureType::Pentaspherical,
                   StructureType::HoleEffectCos}) {
        auto m = base;
        m.structures.push_back({t, 1.0, 5.0, 1.5, {}});
        expect_refused(to_variowin(m, out), kUnsupportedType);
        CHECK(out.nugget() == 9.0);  // untouched on error
    }
    auto m = base;
    m.structures.push_back({StructureType::Power, 1.0, 1.0, 1.2, {0, 0, 0, 0.5, 1}});
    expect_refused(to_variowin(m, out), kUnsupportedType);  // anisotropic power

    m = base;
    m.nugget_error = 0.1;
    expect_refused(to_variowin(m, out), kErrorNugget);
    auto folded = to_variowin(m, out, true);
    REQUIRE(folded.has_value());
    CHECK(out.nugget() == 0.1);
    CHECK(folded->front().kind == ConversionNote::Kind::Approximation);

    m = base;
    m.structures[0].sill = -1;
    expect_refused(to_variowin(m, out), kInvalidModel);

    // Linear → power exponent 1, sill = C/A.
    m = base;
    m.structures[0] = {StructureType::Linear, 6.0, 3.0, 1.5, {}};
    REQUIRE(to_variowin(m, out).has_value());
    CHECK(out.structures()[0].type == vw::ModelType::Power);
    CHECK(out.structures()[0].rangeMajor == 1.0);
    CHECK(out.structures()[0].sill == 2.0);

    // VarioWin nugget-type structure: dropped with a warning (VarioWin evaluates it as 0).
    vw::VariogramModel v;
    v.setNugget(0.2);
    v.addStructure({vw::ModelType::Nugget, 0.5, 1, 1, 0});
    v.addStructure({vw::ModelType::Spherical, 1.0, 10, 5, 30});
    auto u = from_variowin(v);
    REQUIRE(u.has_value());
    CHECK(u->value.structures.size() == 1);
    CHECK(u->notes.front().kind == ConversionNote::Kind::Warning);
    CHECK(rel_close(u->value.gamma(3, 4, 0), v.evaluate(3, 4, 0)));
    // angleDeg 30 (CCW from +X) is azimuth 60.
    CHECK(rel_close(u->value.structures[0].aniso.azimuth, 60.0));

    vw::VariogramModel bad;
    bad.addStructure({vw::ModelType::Spherical, 1.0, 0.0, 1, 0});
    expect_refused(from_variowin(bad), kInvalidModel);
}

// ------------------------------------------------------------- Gridding Studio -----
TEST_CASE("GS -> unified: gamma equals gs::gridding evaluate (dz = 0)", "[variogram][gs][value]") {
    Rng rng(31);
    for (int k = 0; k < 3000; ++k) {
        const auto g = random_gs(rng);
        auto u = from_gs2d(g);
        REQUIRE(u.has_value());
        REQUIRE_FALSE(u->value.vertical_defined);
        for (int j = 0; j < 10; ++j) {
            const auto d = lag_for(rng, u->value, true);
            INFO("model " << k);
            REQUIRE(rel_close(u->value.gamma(d[0], d[1], 0.0), g.evaluate(d[0], d[1]), 1e-12));
        }
    }
}

TEST_CASE("GS -> unified -> GS parameter round trip (10,000 models)", "[variogram][gs][property]") {
    Rng rng(32);
    for (int k = 0; k < 10000; ++k) {
        const auto g = random_gs(rng);
        auto u = from_gs2d(g);
        REQUIRE(u.has_value());
        gsg::VariogramModel b;
        REQUIRE(to_gs2d(u->value, b).has_value());
        REQUIRE(b.nugget_error == g.nugget_error);
        REQUIRE(b.nugget_micro == g.nugget_micro);
        REQUIRE(b.components.size() == g.components.size());
        for (std::size_t i = 0; i < g.components.size(); ++i) {
            const auto &x = g.components[i], &y = b.components[i];
            INFO("model " << k << " component " << i);
            REQUIRE(x.type == y.type);
            REQUIRE(x.scale == y.scale);
            REQUIRE(rel_close(x.range, y.range));
            if (x.type == gsg::VariogramModelType::Power) REQUIRE(x.power == y.power);
            REQUIRE(rel_close(x.anisotropy.ratio, y.anisotropy.ratio));
            if (x.anisotropy.ratio != 1.0)  // the axis direction is defined modulo 180°
                REQUIRE(angle_diff(x.anisotropy.angle_degrees, y.anisotropy.angle_degrees, 180.0) <= 1e-12 * 360);
        }
    }
}

TEST_CASE("unified -> GS: horizontal section is exact for dz = 0 (dipping/plunging models)",
          "[variogram][gs][section]") {
    Rng rng(33);
    for (int k = 0; k < 5000; ++k) {
        const auto m = gw::test::random_model(rng, kGsTypes, 4, /*flat=*/k % 5 == 0, /*error nugget*/ true);
        gsg::VariogramModel g;
        auto r = to_gs2d(m, g);
        REQUIRE(r.has_value());
        for (int j = 0; j < 10; ++j) {
            const auto d = lag_for(rng, m, true);
            INFO("model " << k << " lag " << d[0] << "," << d[1]);
            REQUIRE(rel_close(g.evaluate(d[0], d[1]), m.gamma(d[0], d[1], 0.0), 1e-12));
        }
        for (const auto& d : gw::test::axis_lags(42.0, true))
            REQUIRE(rel_close(g.evaluate(d[0], d[1]), m.gamma(d[0], d[1], 0.0), 1e-12));
    }
}

TEST_CASE("unified -> GS: flat models reduce to theta = 90 - az, rho = 1/anis1", "[variogram][gs][section]") {
    VariogramModel m;
    m.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {30, 0, 0, 0.25, 0.1}});
    m.structures.push_back({StructureType::Exponential, 1.0, 10.0, 1.5, {30, 0, 0, 2.0, 1.0}});
    gsg::VariogramModel g;
    REQUIRE(to_gs2d(m, g).has_value());
    CHECK(rel_close(g.components[0].anisotropy.angle_degrees, 60.0));
    CHECK(g.components[0].anisotropy.ratio == 4.0);
    CHECK(g.components[0].range == 10.0);
    // anis1 > 1: the axes swap.
    CHECK(angle_diff(g.components[1].anisotropy.angle_degrees, 150.0, 180.0) < 1e-12);
    CHECK(g.components[1].anisotropy.ratio == 2.0);
    CHECK(g.components[1].range == 20.0);

    // A 90° dip leaves only the minor axis and the vertical axis horizontal.
    VariogramModel dip;
    dip.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {0, 90, 0, 0.5, 0.2}});
    REQUIRE(to_gs2d(dip, g).has_value());
    CHECK(rel_close(g.components[0].range, 5.0, 1e-12));
    CHECK(rel_close(g.components[0].anisotropy.ratio, 2.5, 1e-12));
    CHECK(angle_diff(g.components[0].anisotropy.angle_degrees, 0.0, 180.0) < 1e-9);
}

TEST_CASE("GS refusals and nugget components", "[variogram][gs][refusal]") {
    VariogramModel m;
    m.structures.push_back({StructureType::HoleEffectCos, 1.0, 10.0, 1.5, {}});
    gsg::VariogramModel out;
    out.nugget_micro = 7;
    expect_refused(to_gs2d(m, out), kUnsupportedType);
    CHECK(out.nugget_micro == 7);
    m.structures[0] = {StructureType::Spherical, 1.0, -10.0, 1.5, {}};
    expect_refused(to_gs2d(m, out), kInvalidModel);

    gsg::VariogramModel g;
    g.nugget_micro = 0.1;
    g.components.push_back({gsg::VariogramModelType::Nugget, 0.3, 1.0, 1.5, {1.0, 0.0}});
    g.components.push_back({gsg::VariogramModelType::Spherical, 1.0, 10.0, 1.5, {2.0, 30.0}});
    auto u = from_gs2d(g);
    REQUIRE(u.has_value());
    CHECK(rel_close(u->value.nugget_micro, 0.4));
    CHECK(u->value.structures.size() == 1);
    CHECK(rel_close(u->value.structures[0].aniso.azimuth, 60.0));
    CHECK(u->value.structures[0].aniso.anis1 == 0.5);
    for (double x : {0.5, 3.0, 12.0}) CHECK(rel_close(u->value.gamma(x, x / 2, 0), g.evaluate(x, x / 2)));

    gsg::VariogramModel bad;
    bad.components.push_back({gsg::VariogramModelType::Spherical, 1.0, 10.0, 1.5, {0.5, 0.0}});  // rho < 1
    expect_refused(from_gs2d(bad), kInvalidModel);
}
