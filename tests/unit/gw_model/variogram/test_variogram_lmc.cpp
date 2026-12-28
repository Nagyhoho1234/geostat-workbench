// Coregionalization: positive semi-definiteness of the LMC (docs/plan.md §3.4.4).
#include "variogram_test_support.hpp"

#include <catch2/catch_approx.hpp>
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

// ---- leftovers round, item 3: validate(), LMC matrices, PSD projection ----------------------

TEST_CASE("validate gives one detail code per kind of refusal", "[variogram][lmc]") {
    REQUIRE(two_vars(0.1, 1.2, 0.3).validate().has_value());

    CoregionalizationModel empty;
    CHECK(detail_code(empty.validate().error()) == kLmcLayout);

    auto c = two_vars(0.1, 1.2, 0.3);
    c.variables = {"Cu"};
    CHECK(detail_code(c.validate().error()) == kLmcLayout);
    c.variables = {"Cu", "Cu"};
    CHECK(detail_code(c.validate().error()) == kLmcLayout);
    c.variables = {"Cu", ""};
    CHECK(detail_code(c.validate().error()) == kLmcLayout);

    c = two_vars(0.1, 1.2, 0.3);
    c.models[0][0].structures[0].length = -1.0;
    CHECK(detail_code(c.validate().error()) == kInvalidModel);

    // A cross structure the direct models do not have.
    c = two_vars(0.1, 1.0, 0.2);
    c.models[0][1].structures.push_back({StructureType::Gaussian, 0.01, 5.0, 1.5, {}});
    c.models[1][0] = c.models[0][1];
    auto r = c.validate();
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == kLmcStructures);
    CHECK(r.error().message.find("Cu/Au") != std::string::npos);

    // A cross nugget without a direct nugget.
    c = two_vars(0.1, 1.0, 0.2);
    c.models[1][1].nugget_micro = 0.0;
    CHECK(detail_code(c.validate().error()) == kLmcStructures);

    CHECK(detail_code(two_vars(0.1, 1.5, 0.3).validate().error()) == kLmcNotPsd);
}

TEST_CASE("LMC matrices round trip and give every member the same basic structures", "[variogram][lmc]") {
    auto c = two_vars(0.1, 1.2, 0.0);   // the cross member has no exponential structure
    auto m = c.matrices();
    REQUIRE(m);
    REQUIRE(m->basic.size() == 2);
    CHECK(m->basic[0].type == StructureType::Spherical);
    CHECK(m->basic[0].sill == 0.0);
    CHECK(m->sills[0] == std::vector<std::vector<double>>{{1.0, 1.2}, {1.2, 2.0}});
    CHECK(m->sills[1] == std::vector<std::vector<double>>{{0.5, 0.0}, {0.0, 0.3}});
    CHECK(m->nugget_micro == std::vector<std::vector<double>>{{0.2, 0.1}, {0.1, 0.1}});

    auto back = CoregionalizationModel::from_matrices(c.variables, *m);
    REQUIRE(back.size() == 2);
    REQUIRE(back.models[0].size() == 2);   // full layout
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t j = 0; j < 2; ++j) {
            const auto* x = back.member(i, j);
            const auto* y = c.member(i, j);
            REQUIRE(x);
            REQUIRE(x->structures.size() == 2);
            CHECK(x->nugget_micro == y->nugget_micro);
            for (double h : {0.0, 3.0, 12.0, 70.0})
                CHECK(std::abs(x->gamma(h, 0.5 * h, 0.0) - y->gamma(h, 0.5 * h, 0.0)) < 1e-12);
        }
    CHECK(back.validate().has_value());
    // Packed and full layouts address the same members.
    CoregionalizationModel packed{c.variables, {{c.models[0][0], c.models[0][1]}, {c.models[1][1]}}};
    CHECK(packed.member(1, 0) == &packed.models[0][1]);
    CHECK(packed.member(1, 1) == &packed.models[1][0]);
    CHECK(packed.member(2, 0) == nullptr);
}

TEST_CASE("nearest_psd projects onto the PSD cone", "[variogram][lmc]") {
    const std::vector<std::vector<double>> b{{1.0, 2.0}, {2.0, 1.0}};   // eigenvalues 3, -1
    CHECK(smallest_eigenvalue(b) == Catch::Approx(-1.0));
    const auto p = nearest_psd(b);
    CHECK(smallest_eigenvalue(p) >= -1e-12);
    CHECK(p[0][0] == Catch::Approx(1.5));
    CHECK(p[0][1] == Catch::Approx(1.5));
    const std::vector<std::vector<double>> ok{{2.0, 0.5}, {0.5, 1.0}};
    const auto same = nearest_psd(ok);
    CHECK(same[0][1] == Catch::Approx(0.5));
    CHECK(same[1][1] == Catch::Approx(1.0));
}
