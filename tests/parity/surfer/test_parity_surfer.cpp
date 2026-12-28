// Surfer parity of the Workbench 2D kriging (validation stream, label parity).
//
// Fixtures: tests/parity/surfer/data/*.json, written by
// tools/validation/three_way.py --export-fixtures from Surfer 30.01.218 grids
// produced by the C:\gridding\surfer-compare harness (and Gridding Studio's
// gridding-cli / gs_krige grids of the same cases). Each fixture holds the case
// (data points, grid, model, search), Surfer's value and standard-deviation
// grids and Gridding Studio's grids. Surfer is not needed at test time.
//
// Checks (docs/validation/report.md):
//   class "tight": every engine listed in "engines" matches Surfer's value grid
//     to 1e-6 × data z-range (PLAN.md "Tight") and, with the default Surfer
//     std-dev convention, Surfer's std-dev grid to 1e-6 × its maximum; with
//     variance_includes_error_nugget = false, sd² + nugget_error reproduces
//     Surfer's sd² (the convention is the only difference).
//   class "block": block kriging. gs.kriging2d with block_rule "surfer" (Surfer's
//     3x3 weight table, corners 25/384; docs/validation/findings.md V-F8) matches
//     Surfer's value and std-dev grids in the tight class; with the default
//     Gauss-Legendre weights (Gridding Studio) the gap is pinned to ±10 % of the
//     measured "gauss_legendre_vs_surfer_max_abs".
//   gs.kriging2d always reproduces Gridding Studio's value grid (regression
//   oracle, plan §9.3) to "gs_tolerance" (0 = bit-identical).
#include "surfer_case.hpp"

#include "gw/estim/krige3d.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using nlohmann::json;
using namespace gw;
namespace fs = std::filesystem;

namespace {

const fs::path kFixtures = GW_SURFER_FIXTURES_DIR;

std::vector<double> arr(const json& a) {
    std::vector<double> v;
    for (const auto& x : a) v.push_back(x.is_null() ? std::numeric_limits<double>::quiet_NaN() : x.get<double>());
    return v;
}

struct Diff {
    double max_abs = 0.0;
    int mask_mismatch = 0;
    std::size_t compared = 0;
};

Diff diff(const std::vector<double>& a, const std::vector<double>& b) {
    Diff d;
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        const bool fa = std::isfinite(a[i]), fb = std::isfinite(b[i]);
        if (fa != fb) {
            ++d.mask_mismatch;
            continue;
        }
        if (!fa) continue;
        d.max_abs = std::max(d.max_abs, std::abs(a[i] - b[i]));
        ++d.compared;
    }
    return d;
}

std::vector<double> squared(std::vector<double> v) {
    for (double& x : v) x *= x;
    return v;
}

double max_finite(const std::vector<double>& v) {
    double m = 0.0;
    for (double x : v)
        if (std::isfinite(x)) m = std::max(m, std::abs(x));
    return m;
}

struct Run {
    std::vector<double> estimate, stddev;
};

Run run(const std::string& engine, const json& fx, bool surfer_convention) {
    json req = fx;
    req["variance_includes_error_nugget"] = surfer_convention;
    const auto pts = validation::points_of(fx.at("points"));
    validation::KrigingCase kc;
    const auto why = validation::make_kriging_case(req, pts, kc);
    INFO(why);
    REQUIRE(why.empty());
    JobContext ctx;
    Result<Grid> g = Grid{};
    if (engine == "gs.kriging2d") {
        engines::ServiceRegistry reg;
        engines::register_engine_services(reg);
        auto est = reg.create<engines::IEstimator>(engines::ids::kGsKriging);
        REQUIRE(est);
        g = est->run(kc.data, kc.model, kc.params, kc.def, ctx);
    } else {
        g = estim::krige3d(kc.data, kc.model, kc.params, kc.def, ctx);
    }
    INFO(engine << ": " << (g ? std::string() : g.error().message));
    REQUIRE(g);
    Run r;
    r.estimate = *g->band("estimate");
    if (const auto* sd = g->band("stddev")) r.stddev = *sd;
    return r;
}

std::vector<fs::path> fixtures() {
    std::vector<fs::path> v;
    if (fs::exists(kFixtures))
        for (const auto& e : fs::directory_iterator(kFixtures))
            if (e.path().extension() == ".json") v.push_back(e.path());
    std::sort(v.begin(), v.end());
    return v;
}

json load(const fs::path& p) {
    std::ifstream in(p);
    return json::parse(in);
}

}  // namespace

TEST_CASE("Surfer fixtures are present", "[parity][surfer]") {
    const auto v = fixtures();
    REQUIRE(v.size() >= 20);
}

TEST_CASE("Workbench kriging matches Surfer (tight cases)", "[parity][surfer]") {
    for (const auto& path : fixtures()) {
        const json fx = load(path);
        if (fx.at("class") != "tight") continue;
        const double zr = fx.at("z_range").get<double>();
        const auto s_est = arr(fx.at("surfer").at("estimate"));
        const bool have_sd = fx.at("surfer").contains("stddev");
        const auto s_sd = have_sd ? arr(fx.at("surfer").at("stddev")) : std::vector<double>{};
        const double e = fx.at("params").value("nugget_error", 0.0);
        for (const auto& eng : fx.at("engines")) {
            const std::string engine = eng.get<std::string>();
            DYNAMIC_SECTION(fx.at("name").get<std::string>() << " / " << engine) {
                const Run r = run(engine, fx, true);
                const Diff dv = diff(r.estimate, s_est);
                INFO("value max abs " << dv.max_abs << " (z range " << zr << ")");
                CHECK(dv.mask_mismatch == 0);
                CHECK(dv.max_abs <= 1e-6 * zr);
                if (have_sd) {
                    const double scale = max_finite(s_sd);
                    const Diff ds = diff(r.stddev, s_sd);
                    INFO("stddev max abs " << ds.max_abs << " (max " << scale << ")");
                    CHECK(ds.mask_mismatch == 0);
                    CHECK(ds.max_abs <= 1e-6 * scale);
                    // noise-free convention + e reproduces Surfer's variance
                    const Run nf = run(engine, fx, false);
                    std::vector<double> conv(nf.stddev.size());
                    for (std::size_t i = 0; i < conv.size(); ++i) conv[i] = std::sqrt(nf.stddev[i] * nf.stddev[i] + e);
                    CHECK(diff(conv, s_sd).max_abs <= 1e-6 * scale);
                    if (e > 0.0) CHECK(diff(nf.stddev, s_sd).max_abs > 1e-3 * scale);   // the convention matters
                }
            }
        }
    }
}

TEST_CASE("gs.kriging2d reproduces Gridding Studio (regression oracle)", "[parity][surfer]") {
    for (const auto& path : fixtures()) {
        const json fx = load(path);
        if (!fx.contains("gridding_studio")) continue;
        DYNAMIC_SECTION(fx.at("name").get<std::string>()) {
            const double tol = fx.value("gs_tolerance", 0.0);
            json req = fx;
            req.erase("block_rule");   // Gridding Studio's block weights (Gauss-Legendre, the default)
            const Run r = run("gs.kriging2d", req, false);
            const Diff dv = diff(r.estimate, arr(fx.at("gridding_studio").at("estimate")));
            INFO("value max abs " << dv.max_abs);
            CHECK(dv.mask_mismatch == 0);
            // The oracle was recorded with MSVC; another compiler may round the
            // last bits differently (GCC 13: 9e-13 on diablo11 values ~1000).
            CHECK(dv.max_abs <= std::max(tol, 1e-12 * max_finite(r.estimate)));
            if (fx.at("gridding_studio").contains("stddev")) {
                const auto gs_sd = arr(fx.at("gridding_studio").at("stddev"));
                const Diff ds = diff(r.stddev, gs_sd);
                // Block-kriging variances are differences of covariance sums; the
                // square root enlarges another compiler's last-bit noise where the
                // variance is small (GCC 13: 2.6e-8 on stddev ~125), so the
                // variances are compared as well, relative to the largest one.
                const Diff dvar = diff(squared(r.stddev), squared(gs_sd));
                INFO("stddev max abs " << ds.max_abs << ", variance max abs " << dvar.max_abs);
                CHECK((ds.max_abs <= std::max(tol, 1e-12 * max_finite(r.stddev)) ||
                       dvar.max_abs <= 1e-12 * max_finite(squared(gs_sd))));
            }
        }
    }
}

TEST_CASE("Block kriging matches Surfer with Surfer's block weights (tight)", "[parity][surfer]") {
    int n_block = 0;
    for (const auto& path : fixtures()) {
        const json fx = load(path);
        if (fx.at("class") != "block") continue;
        ++n_block;
        const double zr = fx.at("z_range").get<double>();
        const auto s_est = arr(fx.at("surfer").at("estimate"));
        const auto s_sd = arr(fx.at("surfer").at("stddev"));
        const double scale = max_finite(s_sd);
        DYNAMIC_SECTION(fx.at("name").get<std::string>()) {
            REQUIRE(fx.at("block_rule") == "surfer");
            REQUIRE(fx.at("engines").size() == 1);
            // Surfer's table: values and standard deviations in the tight class
            const Run r = run("gs.kriging2d", fx, true);
            const Diff dv = diff(r.estimate, s_est);
            INFO("value max abs " << dv.max_abs << " (z range " << zr << ")");
            CHECK(dv.mask_mismatch == 0);
            CHECK(dv.max_abs <= 1e-6 * zr);
            const Diff ds = diff(r.stddev, s_sd);
            INFO("stddev max abs " << ds.max_abs << " (max " << scale << ")");
            CHECK(ds.mask_mismatch == 0);
            CHECK(ds.max_abs <= 1e-6 * scale);
            // Surfer adds no error nugget to block variances: both conventions give its grid
            const Run nf = run("gs.kriging2d", fx, false);
            CHECK(diff(nf.stddev, s_sd).max_abs <= 1e-6 * scale);
            // Gridding Studio's normalised Gauss-Legendre weights: the measured gap (±10 %)
            json gl = fx;
            gl["block_rule"] = "gauss-legendre";
            const auto bounds = fx.at("gauss_legendre_vs_surfer_max_abs");
            const Diff dg = diff(run("gs.kriging2d", gl, true).estimate, s_est);
            INFO("Gauss-Legendre block value max abs vs Surfer " << dg.max_abs);
            CHECK(dg.max_abs >= bounds.at(0).get<double>());
            CHECK(dg.max_abs <= bounds.at(1).get<double>());
        }
    }
    CHECK(n_block >= 8);
}

// Finding V-F1 (docs/validation/findings.md): GridDef::to_gs2d builds
// xmax = xmn + (nx−1)·xsiz, and gs_gridding recomputes dx = (xmax − xmin)/(nx−1),
// which can differ from xsiz by one ulp. gs.kriging2d then evaluates nodes that
// are 1 ulp away from xmn + ix·xsiz (Surfer's, Gridding Studio's and
// native.krige3d's node), so a datum bit-identical to a node is not at zero lag
// and a micro nugget smooths it (7.4835 instead of 10). Fixed in wave 4
// (GridDef::to_gs2d picks xmax so that the step is bit-identical to xsiz);
// the test runs with the suite again (tag [v-f1], formerly hidden [known-bug]).
TEST_CASE("V-F1: gs.kriging2d evaluates the nodes of the GridDef (datum on a node, micro nugget)",
          "[v-f1][surfer]") {
    const double xmin = 158.756, xmax = 8262.244;
    const int n = 87;
    const double dx = (xmax - xmin) / double(n - 1);
    const double xs = xmin + 3.0 * dx;   // node 3, Surfer / GS formula
    json fx;
    fx["grid"] = {{"cols", n}, {"rows", 2}, {"xmin", xmin}, {"xmax", xmax}, {"ymin", 0.0}, {"ymax", 1.0}};
    fx["params"] = {{"variogram", json::array({{{"type", "spherical"}, {"scale", 1.0}, {"length", 5000.0}}})},
                    {"nugget_error", 0.0},
                    {"nugget_micro", 0.5},
                    {"search", {{"enable", false}}}};
    fx["points"] = json::array({json::array({xs, 0.0, 10.0}), json::array({xmin, 1.0, 5.0}),
                                json::array({xmax, 1.0, 7.0}), json::array({xmin + 0.5 * (xmax - xmin), 0.5, 3.0})});
    const Run native = run("native.krige3d", fx, true);
    CHECK(native.estimate[3] == 10.0);   // exact at the datum (micro nugget)
    const Run gs = run("gs.kriging2d", fx, true);
    CHECK(gs.estimate[3] == 10.0);       // fails: 7.4835…
}
