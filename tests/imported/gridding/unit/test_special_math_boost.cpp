// gs_expr special functions: the Boost.Math path used on libc++ (macOS) must
// agree with the C++17 std:: special functions used elsewhere. Boost is forced
// here and compared against std:: on standard libraries that have both.
#define GS_FORCE_BOOST_SPECIAL_MATH 1
#include "special_math.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

static_assert(GS_SPECIAL_MATH_USES_BOOST == 1);

TEST_CASE("special math: Boost.Math path matches std:: special functions", "[special_math]") {
#if !defined(__cpp_lib_math_special_functions)
    SKIP("no std:: special math functions to compare against");
#else
    namespace sp = gs::expr::special;
    const std::vector<double> orders = {0.0, 1.0, 2.0, 0.5, 1.5, 3.25, 7.0, 10.0};
    const std::vector<double> xs = {1e-6, 0.1, 0.5, 1.0, 2.0, 3.7, 10.0, 25.0, 50.0};
    for (const double nu : orders) {
        for (const double x : xs) {
            INFO("nu=" << nu << " x=" << x);
            CHECK(sp::cyl_bessel_j(nu, x) == Catch::Approx(std::cyl_bessel_j(nu, x)).epsilon(1e-9).margin(1e-14));
            CHECK(sp::cyl_bessel_i(nu, x) == Catch::Approx(std::cyl_bessel_i(nu, x)).epsilon(1e-9).margin(1e-14));
            if (x >= 0.1) {
                CHECK(sp::cyl_neumann(nu, x) == Catch::Approx(std::cyl_neumann(nu, x)).epsilon(1e-9).margin(1e-14));
                CHECK(sp::cyl_bessel_k(nu, x) == Catch::Approx(std::cyl_bessel_k(nu, x)).epsilon(1e-9).margin(1e-300));
            }
        }
    }
    for (const double a : {0.5, 1.0, 2.0, 3.5, 10.0}) {
        for (const double b : {0.25, 1.0, 2.5, 7.0}) {
            CHECK(sp::beta(a, b) == Catch::Approx(std::beta(a, b)).epsilon(1e-12));
        }
    }
#endif
}

TEST_CASE("special math: Boost.Math path does not throw on domain errors", "[special_math]") {
    namespace sp = gs::expr::special;
    CHECK(std::isnan(sp::cyl_bessel_j(0.5, -1.0)));
    CHECK_NOTHROW(sp::cyl_neumann(0.0, 0.0));
    CHECK_NOTHROW(sp::cyl_bessel_k(1.0, -2.0));
    CHECK(std::isnan(sp::cyl_bessel_k(1.0, -2.0)));
}
