// Coregionalization: positive semi-definiteness of the LMC (docs/plan.md §3.4.4).
#include "variogram_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace gw;
using namespace gw::convention;

namespace {

VariogramModel member(double nugget, double sph, double exp_sill) {
    VariogramModel m;
    m.nugget_micro = nugget;
    Anisotropy3 a;
    a.azimuth = 30;
    a.anis1 = 0.5;
    if (sph != 0) m.structures.push_back({StructureType::Spherical, sph, 50.0, 1.5, a});
    if (exp_sill != 0) m.structures.push_back({StructureType::Exponential, exp_sill, 10.0, 1.5, {}});
    return m;
}

CoregionalizationModel two_vars(double cross_nugget, double cross_sph, double cross_exp) {
    CoregionalizationModel c;
    c.variables = {"Cu", "Au"};
    c.models = {{member(0.2, 1.0, 0.5), member(cross_nugget, cross_sph, cross_exp)},
                {member(cross_nugget, cross_sph, cross_exp), member(0.1, 2.0, 0.3)}};
    return c;
}

}  // namespace

TEST_CASE("a valid LMC passes", "[variogram][lmc]") {
    REQUIRE(two_vars(0.1, 1.2, 0.3).check_positive_semidefinite().has_value());
    // Negative cross sills are fine as long as each matrix stays PSD.
    REQUIRE(two_vars(-0.1, -1.4, -0.38).check_positive_semidefinite().has_value());
    // Boundary: |b12| = sqrt(b11 b22) is PSD (singular).
    REQUIRE(two_vars(0.0, std::sqrt(2.0), 0.0).check_positive_semidefinite().has_value());
}

TEST_CASE("an LMC violating Cauchy-Schwarz is reported", "[variogram][lmc]") {
    for (auto c : {two_vars(0.1, 1.5, 0.3), two_vars(0.3, 1.0, 0.3), two_vars(0.1, 1.0, 0.4)}) {
        auto r = c.check_positive_semidefinite();
        REQUIRE_FALSE(r.has_value());
        CHECK(detail_code(r.error()) == kLmcNotPsd);
    }
}

TEST_CASE("a cross structure absent from the direct models breaks the LMC", "[variogram][lmc]") {
    auto c = two_vars(0.1, 1.0, 0.2);
    c.models[0][1].structures.push_back({StructureType::Gaussian, 0.01, 5.0, 1.5, {}});
    c.models[1][0] = c.models[0][1];
    auto r = c.check_positive_semidefinite();
    REQUIRE_FALSE(r.has_value());
    CHECK(detail_code(r.error()) == kLmcNotPsd);
}

TEST_CASE("three variables, packed upper triangle", "[variogram][lmc]") {
    CoregionalizationModel c;
    c.variables = {"a", "b", "c"};
    // B = [[1, .9, .9], [.9, 1, -.9], [.9, -.9, 1]] has a negative eigenvalue
    // although every 2×2 minor is PSD.
    auto m = [](double s) {
        VariogramModel v;
        v.structures.push_back({StructureType::Spherical, s, 20.0, 1.5, {}});
        return v;
    };
    c.models = {{m(1), m(0.9), m(0.9)}, {m(1), m(-0.9)}, {m(1)}};
    auto r = c.check_positive_semidefinite();
    REQUIRE_FALSE(r.has_value());
    CHECK(detail_code(r.error()) == kLmcNotPsd);
    c.models = {{m(1), m(0.4), m(0.3)}, {m(1), m(-0.2)}, {m(1)}};
    REQUIRE(c.check_positive_semidefinite().has_value());
}

TEST_CASE("malformed coregionalization models are invalid", "[variogram][lmc]") {
    CoregionalizationModel empty;
    auto r = empty.check_positive_semidefinite();
    REQUIRE_FALSE(r.has_value());
    CHECK(detail_code(r.error()) == kInvalidModel);

    auto c = two_vars(0.1, 1.0, 0.2);
    c.variables.push_back("Ag");
    CHECK(detail_code(c.check_positive_semidefinite().error()) == kInvalidModel);

    c = two_vars(0.1, 1.0, 0.2);
    c.models[1].push_back(member(0, 1, 0));
    CHECK(detail_code(c.check_positive_semidefinite().error()) == kInvalidModel);

    c = two_vars(0.1, 1.0, 0.2);
    c.models[0][0].structures[0].sill = -1;  // direct sills must be >= 0
    CHECK(detail_code(c.check_positive_semidefinite().error()) == kInvalidModel);
}

// N-73: an isotropic structure is the same basic structure whatever its azimuth.
TEST_CASE("isotropic structures with different azimuths share a basic structure (N-73)", "[variogram][lmc]") {
    auto iso = [](double sill, double az) {
        VariogramModel m;
        Anisotropy3 a;
        a.azimuth = az;
        m.structures.push_back({StructureType::Spherical, sill, 50.0, 1.5, a});
        return m;
    };
    CoregionalizationModel c;
    c.variables = {"Cu", "Au"};
    c.models = {{iso(1.0, 0.0), iso(0.5, 90.0)}, {iso(0.5, 90.0), iso(1.0, 0.0)}};
    CHECK(c.check_positive_semidefinite().has_value());
    // Anisotropic structures still differ by azimuth.
    c.models[0][0].structures[0].aniso.anis1 = 0.5;
    c.models[1][1].structures[0].aniso.anis1 = 0.5;
    c.models[0][1].structures[0].aniso.anis1 = 0.5;
    c.models[1][0].structures[0].aniso.anis1 = 0.5;
    CHECK_FALSE(c.check_positive_semidefinite().has_value());
    // ... but azimuth 0 and 180 are the same ellipse.
    c.models[0][1].structures[0].aniso.azimuth = 180.0;
    c.models[1][0].structures[0].aniso.azimuth = 180.0;
    CHECK(c.check_positive_semidefinite().has_value());
}
