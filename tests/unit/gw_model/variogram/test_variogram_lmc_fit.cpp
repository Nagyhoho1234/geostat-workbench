// Leftovers round, item 3: Goulard–Voltz fit of an LMC (gw/model/lmc_fit.hpp)
// on synthetic curves computed from a known LMC.
#include "gw/model/convention/convert.hpp"
#include "gw/model/lmc_fit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace gw;
using Catch::Approx;

namespace {

using Matrix = std::vector<std::vector<double>>;

Structure shape(StructureType t, double a) {
    Structure s;
    s.type = t;
    s.length = a;
    return s;
}

// Curves of an LMC: γ_ij(h) at h = 2, 4, …, 40 along north, with a deterministic
// perturbation of relative size `noise`.
std::vector<LmcFitCurve> curves_of(const LmcMatrices& m, double noise) {
    std::vector<LmcFitCurve> out;
    const std::size_t n = m.nugget_micro.size();
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i; j < n; ++j) {
            LmcFitCurve c;
            c.i = i;
            c.j = j;
            c.curve.est = i == j ? Estimator::Semivariogram : Estimator::CrossSemivariogram;
            c.curve.lags.push_back(LagBin{0.0, 0.3, 50, 50, 0.1});   // zero-lag bin: skipped
            for (int l = 1; l <= 20; ++l) {
                const double h = 2.0 * l;
                double v = m.nugget_micro[i][j];
                for (std::size_t k = 0; k < m.basic.size(); ++k) {
                    VariogramModel u;
                    u.structures = {m.basic[k]};
                    u.structures[0].sill = 1.0;
                    v += m.sills[k][i][j] * u.gamma(0.0, h, 0.0);
                }
                v *= 1.0 + noise * std::sin(1.7 * l + 3.1 * double(i) + 5.3 * double(j));
                c.curve.lags.push_back(LagBin{h, h, 100 + l, double(100 + l), v});
            }
            out.push_back(std::move(c));
        }
    return out;
}

}  // namespace

TEST_CASE("Goulard-Voltz recovers a known LMC from its exact curves", "[variogram][lmc][fit]") {
    LmcMatrices truth;
    truth.basic = {shape(StructureType::Spherical, 12.0), shape(StructureType::Exponential, 25.0)};
    truth.nugget_micro = {{0.2, 0.05, 0.0}, {0.05, 0.3, 0.02}, {0.0, 0.02, 0.1}};
    truth.nugget_error = Matrix(3, std::vector<double>(3, 0.0));
    truth.sills = {{{1.0, 0.6, -0.3}, {0.6, 0.8, -0.1}, {-0.3, -0.1, 0.5}},
                   {{0.5, 0.2, 0.1}, {0.2, 0.4, 0.0}, {0.1, 0.0, 0.3}}};
    for (const auto& s : truth.sills) REQUIRE(smallest_eigenvalue(s) > 0.0);
    LmcFitInput in;
    in.variables = {"A", "B", "C"};
    in.basic = truth.basic;
    in.curves = curves_of(truth, 0.0);
    in.max_iterations = 5000;
    in.tolerance = 1e-16;
    auto r = fit_lmc_goulard_voltz(in);
    REQUIRE(r);
    INFO("iterations " << r->iterations << ", wss " << r->weighted_ss);
    CHECK(r->converged);
    CHECK(r->weighted_ss < 1e-8);
    auto m = r->model.matrices();
    REQUIRE(m);
    REQUIRE(m->sills.size() == 2);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) {
            CHECK(m->nugget_micro[i][j] == Approx(truth.nugget_micro[i][j]).margin(1e-4));
            for (std::size_t k = 0; k < 2; ++k) CHECK(m->sills[k][i][j] == Approx(truth.sills[k][i][j]).margin(1e-4));
        }
    CHECK(r->model.validate().has_value());
}

TEST_CASE("Goulard-Voltz keeps every coefficient matrix PSD on noisy curves", "[variogram][lmc][fit]") {
    LmcMatrices truth;
    truth.basic = {shape(StructureType::Spherical, 15.0)};
    truth.nugget_micro = {{0.1, 0.0}, {0.0, 0.1}};
    truth.nugget_error = Matrix(2, std::vector<double>(2, 0.0));
    truth.sills = {{{1.0, 0.99}, {0.99, 1.0}}};   // nearly singular: noise would break PSD
    LmcFitInput in;
    in.variables = {"P", "S"};
    in.basic = truth.basic;
    in.curves = curves_of(truth, 0.15);
    // Inflate the cross curve so that an unconstrained fit is not PSD.
    for (auto& c : in.curves)
        if (c.i != c.j)
            for (auto& b : c.curve.lags) b.value *= 1.3;
    auto r = fit_lmc_goulard_voltz(in);
    REQUIRE(r);
    auto m = r->model.matrices();
    REQUIRE(m);
    CHECK(smallest_eigenvalue(m->nugget_micro) >= -1e-12);
    CHECK(smallest_eigenvalue(m->sills[0]) >= -1e-12);
    CHECK(r->model.validate().has_value());
    // The cross sill is pulled to the Cauchy-Schwarz bound, not beyond it.
    CHECK(m->sills[0][0][1] <= std::sqrt(m->sills[0][0][0] * m->sills[0][1][1]) + 1e-9);
    CHECK(m->sills[0][0][1] > 0.9);
}

TEST_CASE("the LMC fit refuses a missing pair", "[variogram][lmc][fit]") {
    LmcFitInput in;
    in.variables = {"P", "S"};
    in.basic = {shape(StructureType::Spherical, 10.0)};
    LmcMatrices m;
    m.basic = in.basic;
    m.nugget_micro = {{0.0, 0.0}, {0.0, 0.0}};
    m.sills = {{{1.0, 0.5}, {0.5, 1.0}}};
    in.curves = curves_of(m, 0.0);
    in.curves.erase(in.curves.begin() + 1);   // drop the cross curve
    auto r = fit_lmc_goulard_voltz(in);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == convention::kInvalidModel);
    CHECK(r.error().message.find("P x S") != std::string::npos);
}
