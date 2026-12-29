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

// GW-ADAPT: the comparison above needs the C++17 std:: special functions, which
// libc++ (macOS) does not provide, so it skips exactly on the platform that uses
// the Boost path in production. This case checks the Boost path against
// reference values instead (mpmath 1.4, 40 significant digits, rounded to 17),
// on every platform.
TEST_CASE("special math: Boost.Math path matches reference values", "[special_math]") {
    namespace sp = gs::expr::special;
    struct Row { double nu, x, j, y, i, k; };
    static constexpr Row rows[] = {
        {0.0, 0.1, 0.99750156206604003, -1.5342386513503668, 1.0025015629340956, 2.4270690247020166},
        {0.0, 1.0, 0.76519768655796655, 0.088256964215676958, 1.2660658777520083, 0.42102443824070833},
        {0.0, 3.7, -0.39923020337119112, 0.10607431532035411, 8.7386175241693969, 0.015630659921626658},
        {0.0, 10.0, -0.24593576445134834, 0.055671167283599391, 2815.7166284662545, 1.7780062316167652e-5},
        {0.0, 25.0, 0.096266783275958116, -0.12724943226800614, 5774560606.4663103, 3.4641615622131144e-12},
        {1.0, 0.1, 0.049937526036242, -6.4589510947020266, 0.050062526047092695, 9.8538447808706056},
        {1.0, 1.0, 0.44005058574493352, -0.78121282130028872, 0.56515910399248503, 0.60190723019723457},
        {1.0, 3.7, 0.053833987745461791, 0.41667437268380749, 7.4357457965353369, 0.017628035102223263},
        {1.0, 10.0, 0.043472746168861437, 0.24901542420695388, 2670.9883037012547, 1.8648773453825585e-5},
        {1.0, 25.0, -0.1253502495802899, -0.09882996478323741, 5657865129.8787014, 3.5327780731999338e-12},
        {2.5, 0.1, 0.00016808871900334129, -758.20447152837421, 0.00016832901734888535, 1187.0212236418929},
        {2.5, 1.0, 0.049496810228477942, -2.8763878574621614, 0.057098909203048247, 3.2274795311352619},
        {2.5, 3.7, 0.45685188411295336, -0.096504219513778383, 3.414958395937987, 0.032700514975185734},
        {2.5, 10.0, 0.19665848358181841, -0.16417847961494106, 2028.5127573919357, 2.3931325864627889e-5},
        {2.5, 25.0, 0.0020381361533260554, 0.15994828727060677, 5083317345.3369529, 3.9156439481904139e-12},
        {7.0, 0.1, 1.549614867620228e-13, -293476652667.39254, 1.5505836796354093e-13, 460608047990.0019},
        {7.0, 1.0, 1.5023258174368082e-6, -30588.957052123989, 1.5992182312009953e-6, 44207.020331914879},
        {7.0, 3.7, 0.0094904466367358701, -5.702566885081366, 0.022355626305584318, 2.8212362621018054},
        {7.0, 10.0, 0.21671091768505151, 0.201020023779585, 238.02558477578199, 0.0001720257945607574},
        {7.0, 25.0, -0.010168168212703074, 0.16252257251113247, 2138344874.1734312, 9.0076148077980043e-12},
    };
    for (const Row& r : rows) {
        INFO("nu=" << r.nu << " x=" << r.x);
        CHECK(sp::cyl_bessel_j(r.nu, r.x) == Catch::Approx(r.j).epsilon(1e-12));
        CHECK(sp::cyl_neumann(r.nu, r.x) == Catch::Approx(r.y).epsilon(1e-12));
        CHECK(sp::cyl_bessel_i(r.nu, r.x) == Catch::Approx(r.i).epsilon(1e-12));
        CHECK(sp::cyl_bessel_k(r.nu, r.x) == Catch::Approx(r.k).epsilon(1e-12));
    }
    CHECK(sp::beta(0.5, 0.25) == Catch::Approx(5.2441151085842396).epsilon(1e-13));
    CHECK(sp::beta(1.0, 2.5) == Catch::Approx(0.4).epsilon(1e-13));
    CHECK(sp::beta(3.5, 7.0) == Catch::Approx(0.0021114076841631021).epsilon(1e-13));
    CHECK(sp::beta(10.0, 1.0) == Catch::Approx(0.1).epsilon(1e-13));
}
