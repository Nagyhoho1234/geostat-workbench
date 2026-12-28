// Unified variogram model: component formulas, setrot geometry, validation,
// sills and practical ranges (docs/plan.md §3.1, docs/conventions.md §3).
#include "variogram_detail.hpp"
#include "variogram_test_support.hpp"
#include "gw/model/model_curve.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <numbers>

using namespace gw;
using gw::test::rel_close;
using Catch::Matchers::WithinRel;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kDeg = kPi / 180.0;

VariogramModel single(StructureType t, double c, double a, double p = 1.5) {
    VariogramModel m;
    Structure s;
    s.type = t;
    s.sill = c;
    s.length = a;
    s.power = p;
    m.structures.push_back(s);
    return m;
}

// The component table, written out independently of the implementation.
double expected(StructureType t, double c, double p, double h) {
    switch (t) {
        case StructureType::Spherical: return h < 1 ? c * (1.5 * h - 0.5 * std::pow(h, 3)) : c;
        case StructureType::Exponential: return c * (1 - std::exp(-h));
        case StructureType::Gaussian: return c * (1 - std::exp(-h * h));
        case StructureType::Linear: return c * h;
        case StructureType::Power: return c * std::pow(h, p);
        case StructureType::Logarithmic: return c * std::log(h + 1);
        case StructureType::Quadratic: return h < 1 ? c * (2 * h - h * h) : c;
        case StructureType::RationalQuadratic: return c * h * h / (1 + h * h);
        case StructureType::Wave: return c * (1 - std::sin(h) / h);
        case StructureType::Cubic:
            return h < 1 ? c * (7 * h * h - 35.0 / 4 * std::pow(h, 3) + 3.5 * std::pow(h, 5) - 0.75 * std::pow(h, 7))
                         : c;
        case StructureType::Pentaspherical:
            return h < 1 ? c * (15.0 / 8 * h - 1.25 * std::pow(h, 3) + 3.0 / 8 * std::pow(h, 5)) : c;
        case StructureType::HoleEffectCos: return c * (1 - std::cos(kPi * h));
    }
    return NAN;
}

}  // namespace

TEST_CASE("structure type names round-trip", "[variogram][model]") {
    for (auto t : gw::test::kAllTypes) {
        const auto n = structure_type_name(t);
        REQUIRE_FALSE(n.empty());
        REQUIRE(structure_type_from_name(n) == t);
    }
    REQUIRE_FALSE(structure_type_from_name("nugget").has_value());
    REQUIRE_FALSE(is_bounded(StructureType::Linear));
    REQUIRE_FALSE(is_bounded(StructureType::Power));
    REQUIRE_FALSE(is_bounded(StructureType::Logarithmic));
    REQUIRE(is_bounded(StructureType::Wave));
    REQUIRE(is_bounded(StructureType::HoleEffectCos));
}

TEST_CASE("component formulas match the Gridding Studio table", "[variogram][model]") {
    const double c = 2.5, a = 7.0, p = 1.3;
    for (auto t : gw::test::kAllTypes) {
        const auto m = single(t, c, a, p);
        for (double h : {0.01, 0.2, 0.5, 0.999, 1.0, 1.7, 4.0}) {
            INFO(structure_type_name(t) << " h=" << h);
            CHECK(rel_close(m.gamma(h * a, 0, 0), expected(t, c, p, h), 1e-13));
            // Isotropic: any direction with the same length gives the same value.
            CHECK(rel_close(m.gamma(0, -h * a * 0.6, h * a * 0.8), expected(t, c, p, h), 1e-13));
        }
    }
}

TEST_CASE("nuggets: gamma(0) = 0, both nuggets above zero lag", "[variogram][model]") {
    auto m = single(StructureType::Spherical, 1.0, 10.0);
    m.nugget_micro = 0.3;
    m.nugget_error = 0.2;
    REQUIRE(m.gamma(0, 0, 0) == 0.0);
    REQUIRE(rel_close(m.gamma(1e-9, 0, 0), 0.5 + 1.5e-10, 1e-9));
    REQUIRE(m.nugget() == 0.5);
    REQUIRE(m.total_sill() == 1.5);
    REQUIRE(rel_close(m.gamma(100, 0, 0), 1.5));
    REQUIRE(m.covariance(0, 0, 0) == 1.5);
    REQUIRE(rel_close(m.covariance(5, 0, 0), 1.5 - m.gamma(5, 0, 0)));
}

TEST_CASE("setrot geometry: axes of the ellipsoid", "[variogram][model]") {
    gw::test::Rng rng;
    for (int k = 0; k < 2000; ++k) {
        const double az = rng.uniform(-360.0, 720.0);
        const double dip = rng.uniform(-90.0, 90.0);
        const double plunge = rng.uniform(-180.0, 180.0);
        const double a1 = rng.uniform(0.05, 3.0), a2 = rng.uniform(0.05, 3.0);
        auto m = single(StructureType::Linear, 1.0, 1.0);  // gamma = reduced distance
        m.structures[0].aniso = {az, dip, plunge, a1, a2};

        // Independent construction: major axis from azimuth (CW from north) and
        // dip (positive up); minor/vertical axes before the plunge rotation;
        // plunge turns minor towards vertical about the major axis.
        const double sa = std::sin(az * kDeg), ca = std::cos(az * kDeg);
        const double sd = std::sin(dip * kDeg), cd = std::cos(dip * kDeg);
        const double sp = std::sin(plunge * kDeg), cp = std::cos(plunge * kDeg);
        const std::array<double, 3> major = {sa * cd, ca * cd, sd};
        const std::array<double, 3> minor0 = {-ca, sa, 0.0};
        const std::array<double, 3> vert0 = {-sa * sd, -ca * sd, cd};
        std::array<double, 3> minor{}, vert{};
        for (std::size_t i = 0; i < 3; ++i) {
            minor[i] = cp * minor0[i] + sp * vert0[i];
            vert[i] = -sp * minor0[i] + cp * vert0[i];
        }
        const double len = rng.uniform(0.1, 50.0);
        INFO("az=" << az << " dip=" << dip << " plunge=" << plunge);
        REQUIRE(rel_close(m.gamma(len * major[0], len * major[1], len * major[2]), len, 1e-12));
        REQUIRE(rel_close(m.gamma(len * minor[0], len * minor[1], len * minor[2]), len / a1, 1e-12));
        REQUIRE(rel_close(m.gamma(len * vert[0], len * vert[1], len * vert[2]), len / a2, 1e-12));

        // R is orthonormal.
        const auto r = detail::setrot_rotation(az, dip, plunge);
        for (std::size_t i = 0; i < 3; ++i)
            for (std::size_t j = 0; j < 3; ++j) {
                const double d = r[i][0] * r[j][0] + r[i][1] * r[j][1] + r[i][2] * r[j][2];
                REQUIRE(std::abs(d - (i == j ? 1.0 : 0.0)) < 1e-14);
            }
        // gamma(d) = gamma(-d).
        const double dx = rng.uniform(-9, 9), dy = rng.uniform(-9, 9), dz = rng.uniform(-9, 9);
        REQUIRE(rel_close(m.gamma(dx, dy, dz), m.gamma(-dx, -dy, -dz), 1e-14));
    }
}

TEST_CASE("setrot geometry: documented special cases", "[variogram][model]") {
    auto m = single(StructureType::Linear, 1.0, 10.0);
    auto& a = m.structures[0].aniso;
    a.anis1 = 0.5;
    a.anis2 = 0.25;
    // az = 0: major along north (+Y), minor along east, vertical along z.
    REQUIRE(rel_close(m.gamma(0, 10, 0), 1.0));
    REQUIRE(rel_close(m.gamma(10, 0, 0), 2.0));
    REQUIRE(rel_close(m.gamma(0, 0, 10), 4.0));
    // az = 90: major along east.
    a.azimuth = 90;
    REQUIRE(rel_close(m.gamma(10, 0, 0), 1.0));
    REQUIRE(rel_close(m.gamma(0, 10, 0), 2.0));
    // az = 0, dip = 30: the major axis points north and 30° upward.
    a.azimuth = 0;
    a.dip = 30;
    REQUIRE(rel_close(m.gamma(0, 10 * std::cos(30 * kDeg), 10 * std::sin(30 * kDeg)), 1.0));
    REQUIRE(m.gamma(0, 10 * std::cos(30 * kDeg), -10 * std::sin(30 * kDeg)) > 1.5);
    // plunge = 90 (dip 0): the minor axis becomes vertical.
    a.dip = 0;
    a.plunge = 90;
    REQUIRE(rel_close(m.gamma(0, 0, 10), 2.0));
    REQUIRE(rel_close(m.gamma(10, 0, 0), 4.0));
    // anis1 > 1 is allowed: the "minor" axis is then the longer one.
    a.plunge = 0;
    a.anis1 = 2.0;
    REQUIRE(rel_close(m.gamma(10, 0, 0), 0.5));
}

TEST_CASE("covariance, total sill, boundedness, practical range", "[variogram][model]") {
    VariogramModel m;
    m.nugget_micro = 0.1;
    m.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {}});
    m.structures.push_back({StructureType::Exponential, 2.0, 5.0, 1.5, {}});
    m.structures.push_back({StructureType::Gaussian, 0.5, 4.0, 1.5, {}});
    REQUIRE(m.bounded());
    REQUIRE(rel_close(m.total_sill(), 3.6));
    REQUIRE(rel_close(m.practical_range(0), 10.0));
    REQUIRE(rel_close(m.practical_range(1), 15.0));
    REQUIRE(rel_close(m.practical_range(2), 4.0 * std::sqrt(3.0)));
    REQUIRE(std::isnan(m.practical_range(3)));
    // Practical ranges reach 95 % of the sill (exp, gau) or the sill (sph).
    REQUIRE(rel_close(single(StructureType::Exponential, 1, 5).gamma(15, 0, 0), 1 - std::exp(-3.0)));
    REQUIRE(rel_close(single(StructureType::Gaussian, 1, 4).gamma(4 * std::sqrt(3.0), 0, 0), 1 - std::exp(-3.0)));
    REQUIRE(rel_close(single(StructureType::RationalQuadratic, 1, 2).gamma(single(StructureType::RationalQuadratic, 1, 2)
                                                                               .practical_range(0),
                                                                           0, 0),
                      0.95));
    for (double d : {0.0, 1.0, 7.5, 30.0})
        REQUIRE(rel_close(m.covariance(d, 0, 0), m.total_sill() - m.gamma(d, 0, 0), 1e-14, 1e-15));

    m.structures.push_back({StructureType::Power, 1.0, 1.0, 1.5, {}});
    REQUIRE_FALSE(m.bounded());
    REQUIRE(std::isnan(m.covariance(1, 0, 0)));
    REQUIRE(rel_close(m.total_sill(), 3.6));  // unbounded part excluded
    REQUIRE(std::isnan(m.practical_range(3)));
    for (auto t : {StructureType::Linear, StructureType::Power, StructureType::Logarithmic})
        REQUIRE(std::isnan(single(t, 1, 1).practical_range(0)));
    for (auto t : {StructureType::Quadratic, StructureType::Cubic, StructureType::Pentaspherical}) {
        const auto s = single(t, 2, 3);
        REQUIRE(s.practical_range(0) == 3.0);
        REQUIRE(rel_close(s.gamma(3, 0, 0), 2.0));
    }
}

TEST_CASE("validate refuses out-of-range parameters", "[variogram][model]") {
    auto ok = single(StructureType::Power, 1, 1, 1.5);
    REQUIRE(ok.validate().has_value());
    REQUIRE(VariogramModel{}.validate().has_value());  // empty model is valid (pure nugget 0)

    auto expect_invalid = [](const VariogramModel& m) {
        auto r = m.validate();
        REQUIRE_FALSE(r.has_value());
        REQUIRE(detail_code(r.error()) == convention::kInvalidModel);
    };
    auto m = ok;
    m.nugget_micro = -1;
    expect_invalid(m);
    m = ok;
    m.nugget_error = NAN;
    expect_invalid(m);
    m = ok;
    m.structures[0].sill = -0.1;
    expect_invalid(m);
    m = ok;
    m.structures[0].length = 0;
    expect_invalid(m);
    m = ok;
    m.structures[0].power = 2.0;
    expect_invalid(m);
    m = ok;
    m.structures[0].power = 0.0;
    expect_invalid(m);
    m = ok;
    m.structures[0].aniso.anis1 = 0;
    expect_invalid(m);
    m = ok;
    m.structures[0].aniso.anis2 = INFINITY;
    expect_invalid(m);
    m = ok;
    m.structures[0].aniso.dip = NAN;
    expect_invalid(m);
    m = ok;
    m.structures[0].type = static_cast<StructureType>(42);
    expect_invalid(m);
    // The power exponent is only checked for the power model.
    m = single(StructureType::Spherical, 1, 1, 7.0);
    REQUIRE(m.validate().has_value());
}

TEST_CASE("reduce_azimuth", "[variogram][model]") {
    REQUIRE(detail::reduce_azimuth(0) == 0);
    REQUIRE(detail::reduce_azimuth(360) == 0);
    REQUIRE(detail::reduce_azimuth(-90) == 270);
    REQUIRE(detail::reduce_azimuth(725) == 5);
    const double r = detail::reduce_azimuth(-1e-18);
    REQUIRE(r >= 0.0);
    REQUIRE(r < 360.0);
}

// N-74: a NaN lag gives NaN, not the nugget alone.
TEST_CASE("gamma of a NaN lag is NaN (N-74)", "[variogram][model]") {
    VariogramModel m;
    m.nugget_micro = 0.2;
    m.structures.push_back({StructureType::Spherical, 1.0, 10.0, 1.5, {}});
    CHECK(std::isnan(m.gamma(std::nan(""), 0.0, 0.0)));
    CHECK(m.gamma(20.0, 0.0, 0.0) == 1.2);
}

// N-46: model curves of a GridSteps variogram use each curve's own step.
TEST_CASE("model_curves_like follows each GridSteps curve's step (N-46)", "[variogram][model]") {
    VariogramModel m;
    m.structures.push_back({StructureType::Spherical, 1.0, 100.0, 1.5, {}});
    ExperimentalVariogram ev;
    ev.engine = ExperimentalVariogram::Engine::Gridded;
    ev.bin_layout = BinLayout::GridSteps;
    ev.lag_spacing = 2.0;   // the first curve's step
    ev.nlags = 3;
    for (double step : {2.0, 5.0}) {
        DirectionalCurve c;
        c.head = c.tail = "v";
        for (int k = 1; k <= 3; ++k) c.lags.push_back(LagBin{k * step, k * step, 10, 10.0, 0.1});
        ev.curves.push_back(c);
    }
    const auto curves = model_curves_like(m, ev);
    REQUIRE(curves.size() == 2);
    CHECK(curves[0].lags.back().lag_center == 6.0);
    CHECK(curves[1].lags.back().lag_center == 15.0);
}
