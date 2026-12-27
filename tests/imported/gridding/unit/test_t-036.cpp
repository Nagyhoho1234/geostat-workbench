// =============================================================================
//  tests/unit/test_t-036.cpp — Task T-036: All 12 theoretical variogram models,
//  unlimited nesting and per-component anisotropy.
//
//  Wave 2 / WS-04, Spec Ch. 5, Doc 03 §1 and §2.2.
//  Verification gate: all 12 curves + anisotropic distance verified against
//  the Doc 03 formulas.
// =============================================================================

#include "../../libs/gs_gridding/src/variogram_models.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
#include <algorithm>
#include <cstddef>
#include <iterator>

using namespace gs::gridding;
using gs::core::ErrorCode;

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

constexpr double kEps = 1e-12;

double close_to(double a, double b, double tol = kEps) {
    return std::abs(a - b) <= tol * (1.0 + std::abs(a) + std::abs(b));
}

// Reference implementation directly transcribed from Doc 03 §1 / §2.2.
double ref_aniso_dist(double rho, double theta_deg, double dx, double dy) {
    const double t = theta_deg * kPi / 180.0;
    const double u = std::cos(t) * dx + std::sin(t) * dy;
    const double v = (-rho * std::sin(t)) * dx + (rho * std::cos(t)) * dy;
    return std::sqrt(u * u + v * v);
}

VariogramComponent make(VariogramModelType t, double C, double A,
                        double rho = 1.0, double theta = 0.0) {
    VariogramComponent c;
    c.type = t;
    c.scale = C;
    c.range = A;
    c.anisotropy = Anisotropy{rho, theta};
    return c;
}

}  // namespace

TEST_CASE("T-036: anisotropic distance matches Doc 03 Sec. 1 transform", "[t-036]") {
    // isotropic case: rho = 1 => plain Euclidean
    REQUIRE(close_to(anisotropic_distance(Anisotropy{1.0, 0.0}, 3.0, 4.0), 5.0));
    REQUIRE(close_to(anisotropic_distance(Anisotropy{1.0, 37.0}, 3.0, -4.0), 5.0));

    // theta = 90 deg, rho = 2: u = dy, v = -2*dx
    REQUIRE(close_to(anisotropic_distance(Anisotropy{2.0, 90.0}, 1.0, 0.0), 2.0));
    REQUIRE(close_to(anisotropic_distance(Anisotropy{2.0, 90.0}, 0.0, 1.0), 1.0));

    // arbitrary angles against the explicit matrix form
    const double rhos[] = {1.0, 1.5, 2.0, 4.0, 10.0};
    const double thetas[] = {-135.0, -30.0, 0.0, 30.0, 45.0, 90.0, 123.4, 270.0};
    const double dxs[] = {0.0, 1.0, -2.5, 7.25, -100.0};
    const double dys[] = {0.0, 1.0, 3.5, -0.125, 250.0};
    for (double rho : rhos)
        for (double th : thetas)
            for (double dx : dxs)
                for (double dy : dys) {
                    const double got = anisotropic_distance(Anisotropy{rho, th}, dx, dy);
                    const double ref = ref_aniso_dist(rho, th, dx, dy);
                    REQUIRE(close_to(got, ref, 1e-13));
                }

    // anisotropy is positive-definite-ish: range along major axis > minor axis
    // (dx along principal axis is unscaled, orthogonal is scaled by rho)
    REQUIRE(anisotropic_distance(Anisotropy{3.0, 0.0}, 1.0, 0.0) <
            anisotropic_distance(Anisotropy{3.0, 0.0}, 0.0, 1.0));
}

TEST_CASE("T-036: anisotropic_lag divides distance by range", "[t-036]") {
    const auto c = make(VariogramModelType::Spherical, 2.0, 50.0, 2.0, 30.0);
    const double h = anisotropic_lag(c, 10.0, 20.0);
    const double d = ref_aniso_dist(2.0, 30.0, 10.0, 20.0);
    REQUIRE(close_to(h, d / 50.0, 1e-13));
    REQUIRE(close_to(h * 50.0, d, 1e-12));
}

TEST_CASE("T-036: all 12 model formulas against Doc 03 Sec. 2.2", "[t-036]") {
    const double C = 4.0;
    const double A = 20.0;
    const double lags[] = {0.0, 1e-9, 0.1, 0.25, 0.5, 0.75, 0.999, 1.0, 1.001, 1.5, 2.0, 3.0, 10.0};

    SECTION("1. Nugget") {
        const auto c = make(VariogramModelType::Nugget, 3.0, 1.0);
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(evaluate_component_lag(c, 1e-9) == 3.0);
        REQUIRE(evaluate_component_lag(c, 10.0) == 3.0);
        // via raw displacement the indicator uses ||dp||
        REQUIRE(evaluate_component(c, 0.0, 0.0) == 0.0);
        REQUIRE(evaluate_component(c, 1e-300, 0.0) == 3.0);
    }

    SECTION("2. Spherical") {
        const auto c = make(VariogramModelType::Spherical, C, A);
        for (double h : lags) {
            const double ref = (h < 1.0) ? C * (1.5 * h - 0.5 * h * h * h) : C;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-13));
        }
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(close_to(evaluate_component_lag(c, 1.0), C));
        REQUIRE(evaluate_component_lag(c, 0.5) == C * (0.75 - 0.0625));
    }

    SECTION("3. Exponential") {
        const auto c = make(VariogramModelType::Exponential, C, A);
        for (double h : lags)
            REQUIRE(close_to(evaluate_component_lag(c, h), C * (1.0 - std::exp(-h)), 1e-13));
        REQUIRE(close_to(evaluate_component_lag(c, 1.0) / C, 1.0 - std::exp(-1.0)));
        REQUIRE(close_to(evaluate_component_lag(c, 3.0) / C, 0.950212931632136, 1e-12));
    }

    SECTION("4. Gaussian") {
        const auto c = make(VariogramModelType::Gaussian, C, A);
        for (double h : lags)
            REQUIRE(close_to(evaluate_component_lag(c, h), C * (1.0 - std::exp(-h * h)), 1e-13));
        REQUIRE(close_to(evaluate_component_lag(c, 3.0) / C, 1.0 - std::exp(-9.0), 1e-12));
    }

    SECTION("5. Linear") {
        const auto c = make(VariogramModelType::Linear, C, A);
        // S = C/A, gamma = S * h_aniso = C * h
        for (double h : lags) {
            const double h_aniso = h * A;
            const double ref = (C / A) * h_aniso;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-13));
        }
        REQUIRE(close_to(evaluate_component(c, 3.0, 4.0), (C / A) * 5.0, 1e-12));
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
    }

    SECTION("6. Power") {
        for (double p : {0.25, 0.5, 1.0, 1.5, 1.9}) {
            auto c = make(VariogramModelType::Power, C, A);
            c.power = p;
            for (double h : lags)
                REQUIRE(close_to(evaluate_component_lag(c, h), C * std::pow(h, p), 1e-13));
        }
        // p = 1 reduces to Linear
        auto cp = make(VariogramModelType::Power, C, A);
        cp.power = 1.0;
        const auto cl = make(VariogramModelType::Linear, C, A);
        for (double h : lags)
            REQUIRE(close_to(evaluate_component_lag(cp, h), evaluate_component_lag(cl, h), 1e-13));
    }

    SECTION("7. Logarithmic") {
        const auto c = make(VariogramModelType::Logarithmic, C, A);
        for (double h : lags)
            REQUIRE(close_to(evaluate_component_lag(c, h), C * std::log(h + 1.0), 1e-13));
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        // log of (h_aniso/A + 1)
        const double h_aniso = ref_aniso_dist(1.0, 0.0, 3.0, 4.0);
        REQUIRE(close_to(evaluate_component(c, 3.0, 4.0), C * std::log(h_aniso / A + 1.0), 1e-12));
    }

    SECTION("8. Quadratic") {
        const auto c = make(VariogramModelType::Quadratic, C, A);
        for (double h : lags) {
            const double ref = (h < 1.0) ? C * (2.0 * h - h * h) : C;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-13));
        }
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(evaluate_component_lag(c, 1.0) == C);
    }

    SECTION("9. Rational Quadratic") {
        const auto c = make(VariogramModelType::RationalQuadratic, C, A);
        for (double h : lags)
            REQUIRE(close_to(evaluate_component_lag(c, h),
                             C * (h * h) / (1.0 + h * h), 1e-13));
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(close_to(evaluate_component_lag(c, 1.0), C * 0.5));
    }

    SECTION("10. Wave (Hole-Effect)") {
        const auto c = make(VariogramModelType::Wave, C, A);
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        for (double h : lags) {
            const double ref = (h > 0.0) ? C * (1.0 - std::sin(h) / h) : 0.0;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-12));
        }
        // non-monotonic: rises past sill and comes back
        REQUIRE(evaluate_component_lag(c, 4.493409457909064) / C > 1.0);
        // small-h limit is 0 (smooth: ~ C h^2 / 6)
        REQUIRE(close_to(evaluate_component_lag(c, 0.01) / C, 0.01 * 0.01 / 6.0, 1e-4));
    }

    SECTION("11. Cubic") {
        const auto c = make(VariogramModelType::Cubic, C, A);
        for (double h : lags) {
            const double ref = (h < 1.0)
                ? C * (7.0 * h * h - 8.75 * h * h * h + 3.5 * std::pow(h, 5) -
                       0.75 * std::pow(h, 7))
                : C;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-12));
        }
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(close_to(evaluate_component_lag(c, 1.0), C));
        REQUIRE(close_to(evaluate_component_lag(c, 0.5),
                         C * (7.0 * 0.25 - 8.75 * 0.125 + 3.5 * 0.03125 - 0.75 * 0.0078125),
                         1e-12));
    }

    SECTION("12. Pentaspherical") {
        const auto c = make(VariogramModelType::Pentaspherical, C, A);
        for (double h : lags) {
            const double ref = (h < 1.0)
                ? C * (1.875 * h - 1.25 * h * h * h + 0.375 * std::pow(h, 5))
                : C;
            REQUIRE(close_to(evaluate_component_lag(c, h), ref, 1e-12));
        }
        REQUIRE(evaluate_component_lag(c, 0.0) == 0.0);
        REQUIRE(close_to(evaluate_component_lag(c, 1.0), C));
    }
}

TEST_CASE("T-036: all 12 types are enumerated and named", "[t-036]") {
    REQUIRE(kVariogramModelTypeCount == 12);
    for (int i = 0; i < kVariogramModelTypeCount; ++i) {
        REQUIRE(static_cast<int>(kAllVariogramModelTypes[i]) == i);
        REQUIRE(variogram_model_name(kAllVariogramModelTypes[i]) != "Unknown");
    }
    // bounded models reach the sill exactly at h >= 1
    for (auto t : {VariogramModelType::Spherical, VariogramModelType::Quadratic,
                   VariogramModelType::Cubic, VariogramModelType::Pentaspherical}) {
        REQUIRE(is_transition_model(t));
        const auto c = make(t, 7.0, 1.0);
        REQUIRE(close_to(evaluate_component_lag(c, 1.0), 7.0, 1e-12));
        REQUIRE(close_to(evaluate_component_lag(c, 5.0), 7.0));
    }
    for (auto t : {VariogramModelType::Linear, VariogramModelType::Power,
                   VariogramModelType::Logarithmic, VariogramModelType::Nugget}) {
        REQUIRE_FALSE(is_transition_model(t));
    }
}

TEST_CASE("T-036: per-component anisotropy", "[t-036]") {
    const double rho = 2.0;
    const double theta = 30.0;

    SECTION("major axis at theta, range A along it") {
        auto c = make(VariogramModelType::Spherical, 10.0, 50.0, rho, theta);
        const double t = theta * kPi / 180.0;
        // displacement 50 along the principal axis => h = 1 => sill
        const double dx = 50.0 * std::cos(t);
        const double dy = 50.0 * std::sin(t);
        REQUIRE(close_to(anisotropic_lag(c, dx, dy), 1.0, 1e-12));
        REQUIRE(close_to(evaluate_component(c, dx, dy), 10.0, 1e-12));
        // orthogonal displacement of 25 is stretched by rho to lag 1
        const double ox = -25.0 * std::sin(t);
        const double oy = 25.0 * std::cos(t);
        REQUIRE(close_to(anisotropic_lag(c, ox, oy), 1.0, 1e-12));
        REQUIRE(close_to(evaluate_component(c, ox, oy), 10.0, 1e-12));
    }

    SECTION("Doc 03 §1 matrix vs anisotropic_distance for every model") {
        for (auto t : kAllVariogramModelTypes) {
            const auto c = make(t, 2.5, 12.0, 3.0, 65.0);
            const double dx = 4.0, dy = -9.0;
            const double h = ref_aniso_dist(3.0, 65.0, dx, dy) / 12.0;
            REQUIRE(close_to(evaluate_component(c, dx, dy),
                             evaluate_component_lag(c, h), 1e-12));
        }
    }

    SECTION("G04-style field: Spherical C=10 A=50 aniso(2.0, 30deg)") {
        const auto c = make(VariogramModelType::Spherical, 10.0, 50.0, 2.0, 30.0);
        // distance exactly at range in anisotropic space gives the sill
        for (double phi_deg : {0.0, 17.0, 30.0, 90.0, 150.0}) {
            const double phi = phi_deg * kPi / 180.0;
            // find displacement vector that maps to lag exactly 1:
            // invert: u = cos t dx + sin t dy ; v = rho(-sin t dx + cos t dy)
            // choose (u,v) = (50,0) rotate back.
            const double tt = 30.0 * kPi / 180.0;
            const double u = 50.0 * std::cos(phi);
            const double v = 50.0 * std::sin(phi) / 2.0;
            const double dx = std::cos(tt) * u - std::sin(tt) * v;
            const double dy = std::sin(tt) * u + std::cos(tt) * v;
            REQUIRE(close_to(anisotropic_lag(c, dx, dy), 1.0, 1e-12));
            REQUIRE(close_to(evaluate_component(c, dx, dy), 10.0, 1e-12));
        }
    }
}

TEST_CASE("T-036: nugget handling and model-level evaluation", "[t-036]") {
    VariogramModel m;
    m.nugget_error = 0.5;
    m.nugget_micro = 0.25;
    m.components.push_back(make(VariogramModelType::Spherical, 10.0, 50.0, 2.0, 30.0));
    REQUIRE(close_to(m.nugget(), 0.75));
    // at zero displacement only components with gamma(0)=0 contribute -> 0
    REQUIRE(m.evaluate(0.0, 0.0) == 0.0);
    REQUIRE(m.evaluate_isotropic(0.0) == 0.0);
    const double far = m.evaluate(1e6, 0.0);
    REQUIRE(close_to(far, 0.75 + 10.0, 1e-9));
    REQUIRE(close_to(m.total_sill(), 10.75));

    // Nugget as an explicit component adds up with the isotropic nugget
    VariogramModel m2;
    m2.nugget_error = 0.5;
    m2.components.push_back(make(VariogramModelType::Nugget, 1.5, 1.0));
    m2.components.push_back(make(VariogramModelType::Exponential, 2.0, 10.0));
    REQUIRE(m2.evaluate(0.0, 0.0) == 0.0);
    REQUIRE(close_to(m2.evaluate(1e6, 0.0), 0.5 + 1.5 + 2.0, 1e-9));
}

TEST_CASE("T-036: unlimited nesting sums components with independent anisotropy", "[t-036]") {
    VariogramModel m;
    m.nugget_error = 1.0;
    m.nugget_micro = 0.2;
    // 10 nested components, all different types/anisotropies
    const auto types = std::vector<VariogramModelType>(
        std::begin(kAllVariogramModelTypes), std::end(kAllVariogramModelTypes));
    for (int i = 0; i < 10; ++i) {
        VariogramComponent c;
        c.type = types[static_cast<std::size_t>(i)];
        if (c.type == VariogramModelType::Nugget) c.type = VariogramModelType::Spherical;
        c.scale = 1.0 + 0.5 * i;
        c.range = 5.0 + 3.0 * i;
        c.power = 0.5 + 0.1 * i;  // valid for Power (0 < p < 2)
        c.anisotropy = Anisotropy{1.0 + 0.25 * i, 11.0 * i};
        m.components.push_back(c);
    }
    REQUIRE(m.component_count() == 10);

    const double dx = 12.5, dy = -7.25;
    double expected = m.nugget();
    for (const auto& c : m.components)
        expected += evaluate_component_lag(c, anisotropic_lag(c, dx, dy));
    REQUIRE(close_to(m.evaluate(dx, dy), expected, 1e-12));

    // reordering components leaves the sum invariant
    VariogramModel rev = m;
    std::reverse(rev.components.begin(), rev.components.end());
    REQUIRE(close_to(rev.evaluate(dx, dy), m.evaluate(dx, dy), 1e-12));

    // per-component anisotropy: changing one component's angle changes only
    // that component's contribution
    VariogramModel altered = m;
    altered.components[2].anisotropy.angle_degrees += 45.0;
    const double before = evaluate_component(m.components[2], dx, dy);
    const double after = evaluate_component(altered.components[2], dx, dy);
    REQUIRE_FALSE(close_to(before, after, 1e-6));
    REQUIRE(close_to(altered.evaluate(dx, dy) - m.evaluate(dx, dy), after - before, 1e-12));
}

TEST_CASE("T-036: validation of model parameters", "[t-036]") {
    VariogramModel m;
    REQUIRE(m.validate().has_value());

    m.nugget_error = -1.0;
    REQUIRE_FALSE(m.validate().has_value());
    REQUIRE(m.validate().error().code == ErrorCode::InvalidArgument);
    m.nugget_error = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_FALSE(m.validate().has_value());
    m.nugget_error = 0.0;

    m.components.push_back(make(VariogramModelType::Spherical, 1.0, 0.0));
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().range = -5.0;
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().range = 10.0;
    REQUIRE(m.validate().has_value());

    // anisotropy ratio below 1 rejected
    m.components.back().anisotropy.ratio = 0.5;
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().anisotropy.ratio = 1.0;
    REQUIRE(m.validate().has_value());

    // power domain 0 < p < 2
    m.components.push_back(make(VariogramModelType::Power, 1.0, 10.0));
    m.components.back().power = 0.0;
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().power = 2.0;
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().power = 1.999;
    REQUIRE(m.validate().has_value());

    // scale must be non-negative and finite
    m.components.back().scale = -0.1;
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().scale = std::numeric_limits<double>::infinity();
    REQUIRE_FALSE(m.validate().has_value());
    m.components.back().scale = 1.0;
    REQUIRE(m.validate().has_value());
}
