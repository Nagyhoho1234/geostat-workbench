// Parity of the VarioWin adapters with GSLIB (label "parity"):
//   * GSLIB oracle fixtures v1 (tests/oracle/v1, WS2): declus 2D/3D, nscore
//     unweighted/weighted, backtr linear/power/hyperbolic tails, gamv 2D
//     (omni + 4 directions, 6 estimators), gamv 3D (dip, bandwidths, vertical,
//     isill) and the gamv dip-sign case;
//   * live gamv runs with declustering-style weights (integer weights vs a
//     replicated data file), skipped when GSLIB executables are absent.
// Tolerance: GSLIB class, relative 1e-4 or half the last printed digit.
#include "vw_test_support.hpp"

#include "gw/engines/services.hpp"
#include "vw/transform/data_transform.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;
using gw::test_vw::close;

namespace {

std::unique_ptr<ServiceRegistry> registry() {
    auto r = std::make_unique<ServiceRegistry>();
    register_vw_services(*r);
    return r;
}

void require_fixture(const fs::path& p) {
    if (!fs::exists(p)) SKIP("oracle fixture missing: " << p.string());
}

// GSLIB prints f12.5 / f10.5: half the last digit plus float32 noise.
constexpr double kPrint5 = 1.0e-5;

}  // namespace

// ---------------------------------------------------------------------------------------
TEST_CASE("declus 2D: weights and summary match GSLIB declus", "[parity][declus]") {
    const auto dir = test_vw::oracle_dir("declus_2d");
    require_fixture(dir / "declus.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "third_party/gslib/data/cluster.dat", 1, 2, 0);
    DeclusParams p;
    p.variable = "Primary";
    p.anis_y = 1.0;
    p.anis_z = 1.0;
    p.minimize_mean = true;
    p.ncell = 24;
    p.cmin = 1.0;
    p.cmax = 25.0;
    p.noff = 5;
    JobContext ctx;
    auto out = registry()->create<IDeclusterer>(ids::kCellDeclus)->run(ds, p, ctx);
    REQUIRE(out);
    const auto ref = test_vw::geoeas_rows(dir / "declus.out");
    REQUIRE(ref.size() == out->weights.w.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
        INFO("row " << i);
        CHECK(close(out->weights.w[i], ref[i].back(), 1e-4, kPrint5));
    }
    const auto sum = test_vw::geoeas_rows(dir / "declus.sum");   // first row: size 0, naive mean
    REQUIRE(sum.size() == out->summary.cell_sizes.size() + 1);
    CHECK(close(out->summary.naive_mean, sum[0][1], 1e-4, 5e-4));
    for (std::size_t k = 0; k < out->summary.cell_sizes.size(); ++k) {
        INFO("cell size " << k);
        CHECK(close(out->summary.cell_sizes[k], sum[k + 1][0], 1e-4, 5e-4));
        CHECK(close(out->summary.declustered_means[k], sum[k + 1][1], 1e-4, 5e-4));
    }
}

TEST_CASE("declus 3D: weights match GSLIB declus with Z cell anisotropy", "[parity][declus]") {
    const auto dir = test_vw::oracle_dir("declus_3d");
    require_fixture(dir / "declus.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "tests/data/gslib/pts3d.dat", 1, 2, 3);
    DeclusParams p;
    p.variable = ds.columns[3].name;
    p.anis_y = 1.0;
    p.anis_z = 0.2;
    p.minimize_mean = true;
    p.ncell = 20;
    p.cmin = 5.0;
    p.cmax = 50.0;
    p.noff = 5;
    JobContext ctx;
    auto out = registry()->create<IDeclusterer>(ids::kCellDeclus)->run(ds, p, ctx);
    REQUIRE(out);
    const auto ref = test_vw::geoeas_rows(dir / "declus.out");
    REQUIRE(ref.size() == out->weights.w.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
        INFO("row " << i);
        CHECK(close(out->weights.w[i], ref[i].back(), 1e-4, kPrint5));
    }
    const auto sum = test_vw::geoeas_rows(dir / "declus.sum");
    REQUIRE(sum.size() == out->summary.cell_sizes.size() + 1);
    for (std::size_t k = 0; k < out->summary.cell_sizes.size(); ++k) {
        CHECK(close(out->summary.declustered_means[k], sum[k + 1][1], 1e-4, 5e-4));
    }
}

// ---------------------------------------------------------------------------------------
namespace {

// GSLIB nscore breaks ties with random despiking (each tied datum gets its own
// score); VarioWin gives a tied group one score at the group's mid cumulative
// probability. Both agree on the mean plotting position of the group, so the
// GSLIB scores of a tied group are compared through the mean of their cdf.
void check_nscore(const std::string& case_id, std::optional<std::string> weight_set) {
    const auto dir = test_vw::oracle_dir(case_id);
    require_fixture(dir / "nscore.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "third_party/gslib/data/cluster.dat", 1, 2, 0);
    if (weight_set) {
        WeightSet ws;
        ws.name = *weight_set;
        ws.w = ds.column("Declustering Weight")->values;
        ds.weights.push_back(ws);
    }
    NscoreParams p;
    p.variable = "Primary";
    p.weight_set = weight_set;
    JobContext ctx;
    auto out = registry()->create<ITransform>(ids::kNormalScore)->forward(ds, p, ctx);
    REQUIRE(out);
    const auto ref = test_vw::geoeas_rows(dir / "nscore.out");
    const auto& z = ds.column("Primary")->values;
    REQUIRE(ref.size() == z.size());
    std::map<double, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < z.size(); ++i) groups[z[i]].push_back(i);
    int compared = 0;
    for (const auto& [value, rows] : groups) {
        // Weight-averaged plotting position of the tied GSLIB data = the
        // VarioWin group position (midpoint of the group's weight mass).
        double pbar = 0.0, wsum = 0.0;
        for (auto r : rows) {
            const double w = weight_set ? ds.weights[0].w[r] : 1.0;
            pbar += w * 0.5 * std::erfc(-ref[r].back() / std::sqrt(2.0));
            wsum += w;
        }
        pbar /= wsum;
        const double expect = rows.size() == 1 ? ref[rows[0]].back() : ::vw::transform::inverseNormalCdf(pbar);
        for (auto r : rows) {
            INFO("value " << value << " row " << r << " ours " << out->scores.values[r] << " gslib " << expect);
            CHECK(close(out->scores.values[r], expect, 1e-4, rows.size() == 1 ? kPrint5 : 2e-4));
            ++compared;
        }
    }
    CHECK(compared == static_cast<int>(z.size()));
    // The table holds one entry per distinct value, sorted.
    CHECK(out->table.table.size() == groups.size());
}

}  // namespace

TEST_CASE("nscore unweighted matches GSLIB nscore", "[parity][nscore]") {
    check_nscore("nscore_cluster", std::nullopt);
}

TEST_CASE("nscore with declustering weights matches GSLIB nscore", "[parity][nscore]") {
    check_nscore("nscore_cluster_wt", std::string("declus"));
}

// ---------------------------------------------------------------------------------------
namespace {

void check_backtr(const std::string& case_id, TransformTable::Tail lower, TransformTable::Tail upper) {
    const auto dir = test_vw::oracle_dir(case_id);
    require_fixture(dir / "backtr.out");
    TransformTable t;
    for (const auto& r : test_vw::plain_rows(test_vw::oracle_dir("nscore_cluster_wt") / "nscore.trn"))
        t.table.emplace_back(r[0], r[1]);
    t.zmin = 0.0;
    t.zmax = 60.0;
    t.lower = lower;
    t.upper = upper;
    const auto in = test_vw::geoeas_rows(test_vw::repo_root() / "tests/data/gslib/gauss.dat");
    const auto ref = test_vw::geoeas_rows(dir / "backtr.out");
    REQUIRE(in.size() == ref.size());
    std::vector<double> y;
    for (const auto& r : in) y.push_back(r[0]);
    JobContext ctx;
    auto z = registry()->create<ITransform>(ids::kNormalScore)->back(t, y, ctx);
    REQUIRE(z);
    for (std::size_t i = 0; i < y.size(); ++i) {
        INFO("y = " << y[i]);
        // GSLIB's gcum (A&S 26.2.17, |error| < 7.5e-8) vs the exact cdf: in the
        // far upper tail 1 - G(y) is tiny, so the hyperbolic tail is compared at 1e-3.
        const double rel = (upper.option == 4 && y[i] > 3.0) ? 1e-3 : 1e-4;
        CHECK(close((*z)[i], ref[i].back(), rel, kPrint5));
    }
}

}  // namespace

TEST_CASE("backtr linear tails match GSLIB backtr", "[parity][backtr]") {
    check_backtr("backtr_linear", {1, 0.0}, {1, 60.0});
}
TEST_CASE("backtr power tails match GSLIB backtr", "[parity][backtr]") {
    check_backtr("backtr_power", {2, 2.5}, {2, 0.5});
}
TEST_CASE("backtr hyperbolic upper tail matches GSLIB backtr", "[parity][backtr]") {
    check_backtr("backtr_hyper", {1, 0.0}, {4, 1.5});
}

// ---------------------------------------------------------------------------------------
namespace {

// Compares one engine curve with a gamv block (gamv lag il = engine lag il-2).
void check_curve(const DirectionalCurve& c, const test_vw::GamvBlock& b, bool omni, bool means = true) {
    // gamv's correlogram of a single pair divides float32 round-off by
    // round-off (the variances are exactly 0); such lags are not compared.
    const bool corr = c.est == Estimator::Correlogram;
    INFO("gamv block: " << b.title);
    REQUIRE(b.lags.size() == c.lags.size() + 1);
    for (std::size_t k = 0; k < c.lags.size(); ++k) {
        const auto& g = b.lags[k + 1];
        const auto& l = c.lags[k];
        INFO("lag " << g.il << " gamv gam/hm/tm " << g.gam << " " << g.hm << " " << g.tm << " ours "
                    << l.value << " " << l.head_mean << " " << l.tail_mean << " np " << g.np << "/" << l.pairs);
        CHECK(g.np == (omni ? 2 : 1) * l.pairs);
        if (g.np == 0 || (corr && l.pairs < 2)) continue;
        CHECK(close(l.mean_distance, g.dist, 1e-4, 5e-4));
        CHECK(close(l.value, g.gam, 1e-4, kPrint5));
        if (means) {
            // D-05: the engine codes the cdf indicator i = 1 if z <= c (ik3d/sisim); gamv
            // ivtype 9 codes the complement (0 if z < c). Without ties at the cutoff the
            // variogram is identical and the means are complementary.
            const bool ind = c.est == Estimator::Indicator;
            CHECK(close(l.head_mean, ind ? 1.0 - g.hm : g.hm, 1e-4, kPrint5));
            CHECK(close(l.tail_mean, ind ? 1.0 - g.tm : g.tm, 1e-4, kPrint5));
        }
    }
}

}  // namespace

TEST_CASE("gamv 2D: omni + 4 directions, six estimators match GSLIB gamv", "[parity][gamv]") {
    const auto dir = test_vw::oracle_dir("gamv_2d");
    require_fixture(dir / "gamv.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "third_party/gslib/data/cluster.dat", 1, 2, 0);
    ExpVarParams p;
    p.lag_spacing = 2.5;
    p.lag_tol = 1.25;
    p.nlags = 10;
    p.directions = {{0.0, 90.0, 50.0, 0.0, 90.0, 50.0},
                    {0.0, 22.5, 10.0, 0.0, 90.0, 50.0},
                    {45.0, 22.5, 10.0, 0.0, 90.0, 50.0},
                    {90.0, 22.5, 10.0, 0.0, 90.0, 50.0},
                    {135.0, 22.5, 10.0, 0.0, 90.0, 50.0}};
    // gamv variogram number (1-based) -> request
    struct Req { int gamv_index; VariablePair vp; };
    const std::vector<Req> reqs = {
        {1, {"Primary", "Primary", Estimator::Semivariogram, 0.0}},
        {2, {"Secondary", "Secondary", Estimator::Semivariogram, 0.0}},
        {4, {"Primary", "Primary", Estimator::Covariance, 0.0}},
        {5, {"Primary", "Primary", Estimator::Correlogram, 0.0}},
        {9, {"Primary", "Primary", Estimator::Madogram, 0.0}},
        {10, {"Primary", "Primary", Estimator::Indicator, 2.5}},
    };
    for (const auto& r : reqs) p.variables.push_back(r.vp);
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    REQUIRE(ev->curves.size() == reqs.size() * 5);
    const auto blocks = test_vw::read_gamv(dir / "gamv.out");
    REQUIRE(blocks.size() == 10 * 5);
    for (std::size_t iv = 0; iv < reqs.size(); ++iv) {
        for (std::size_t id = 0; id < 5; ++id) {
            const auto& block = blocks[static_cast<std::size_t>(reqs[iv].gamv_index - 1) * 5 + id];
            check_curve(ev->curves[iv * 5 + id], block, id == 0);
        }
    }
}

TEST_CASE("gamv 3D: dip, bandwidths, vertical, standardized sill match GSLIB gamv", "[parity][gamv]") {
    const auto dir = test_vw::oracle_dir("gamv_3d");
    require_fixture(dir / "gamv.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "tests/data/gslib/pts3d.dat", 1, 2, 3);
    const std::string var = ds.columns[3].name;
    ExpVarParams p;
    p.lag_spacing = 3.0;
    p.lag_tol = 1.5;
    p.nlags = 12;
    p.standardize_sill = true;
    p.directions = {{0.0, 90.0, 1000.0, 0.0, 10.0, 2.0},  {30.0, 22.5, 15.0, 0.0, 10.0, 3.0},
                    {120.0, 22.5, 15.0, 0.0, 10.0, 3.0}, {0.0, 90.0, 1000.0, 90.0, 10.0, 3.0},
                    {30.0, 22.5, 15.0, 20.0, 15.0, 5.0}, {30.0, 22.5, 15.0, -20.0, 15.0, 5.0}};
    p.variables = {{var, var, Estimator::Semivariogram, 0.0}, {var, var, Estimator::Correlogram, 0.0}};
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    const auto blocks = test_vw::read_gamv(dir / "gamv.out");
    REQUIRE(blocks.size() == 12);
    REQUIRE(ev->curves.size() == 12);
    for (std::size_t i = 0; i < 12; ++i) {
        const bool omni = p.directions[i % 6].az_tol >= 90.0;
        check_curve(ev->curves[i], blocks[i], omni);
    }
}

TEST_CASE("gamv dip sign: positive dip is up along the azimuth (as gamv)", "[parity][gamv]") {
    const auto dir = test_vw::oracle_dir("gamv_dipsign");
    require_fixture(dir / "gamv.out");
    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "tests/data/gslib/dipcheck.dat", 1, 2, 3);
    const std::string var = ds.columns[3].name;
    ExpVarParams p;
    p.lag_spacing = 2.0;
    p.lag_tol = 1.0;
    p.nlags = 5;
    p.directions = {{0.0, 10.0, 1.0, 30.0, 5.0, 1.0}, {0.0, 10.0, 1.0, -30.0, 5.0, 1.0}};
    p.variables = {{var, var, Estimator::Semivariogram, 0.0}};
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    const auto blocks = test_vw::read_gamv(dir / "gamv.out");
    REQUIRE(blocks.size() == 2);
    check_curve(ev->curves[0], blocks[0], false);
    check_curve(ev->curves[1], blocks[1], false);
    bool some_pairs = false;
    for (const auto& l : ev->curves[0].lags) {
        if (l.pairs > 0) some_pairs = true;
        CHECK(std::abs(l.value) < 1e-9);
    }
    CHECK(some_pairs);
}

// ---------------------------------------------------------------------------------------
// Live gamv: integer pair weights w_i*w_j equal a data file where point i is
// repeated w_i times (the copies only add zero-distance pairs, which gamv puts
// in lag 1 and the engine does not report).
TEST_CASE("gamv with weights: weighted engine = gamv on replicated data (live)", "[parity][gamv][live]") {
    const std::string bin = GW_GSLIB_BIN_DIR;
    const char* env = std::getenv("GW_GSLIB_BIN_DIR");
    const fs::path bindir = env && *env ? fs::path(env) : fs::path(bin);
#if defined(_WIN32)
    const fs::path exe = bindir / "gamv.exe";
#else
    const fs::path exe = bindir / "gamv";
#endif
    if (bin.empty() && !(env && *env)) SKIP("GSLIB executables not configured");
    if (!fs::exists(exe)) SKIP("gamv executable not found: " << exe.string());

    auto ds = test_vw::load_geoeas(test_vw::repo_root() / "tests/data/gslib/pts3d.dat", 1, 2, 3);
    const std::string var = ds.columns[3].name;
    const std::size_t n = ds.row_count();
    WeightSet ws;
    ws.name = "w";
    for (std::size_t i = 0; i < n; ++i) ws.w.push_back(static_cast<double>(1 + (i * 7) % 3));
    ds.weights.push_back(ws);

    const fs::path work = fs::path(GW_TEST_WORK_DIR) / "gamv_weighted";
    fs::create_directories(work);
    {
        std::ofstream d(work / "rep.dat");
        d << "replicated\n4\nX\nY\nZ\nV\n";
        d.precision(10);
        for (std::size_t i = 0; i < n; ++i)
            for (int c = 0; c < static_cast<int>(ws.w[i]); ++c)
                d << ds.columns[0].values[i] << ' ' << ds.columns[1].values[i] << ' '
                  << ds.columns[2].values[i] << ' ' << ds.columns[3].values[i] << '\n';
        std::ofstream par(work / "gamv.par");
        par << "Parameters for GAMV\n*******************\n\nSTART OF PARAMETERS:\n"
            << "rep.dat\n1 2 3\n1 4\n-1.0e21 1.0e21\ngamv.out\n8\n4.1\n2.05\n4\n"
            << "0.0 90.0 1.0e21 0.0 90.0 1.0e21\n"
            << "30.0 22.5 20.0 0.0 15.0 5.0\n"
            << "120.0 22.5 20.0 0.0 15.0 5.0\n"
            << "30.0 22.5 20.0 20.0 15.0 5.0\n"
            << "0\n1\n1 1 1\n";
    }
    fs::remove(work / "gamv.out");
#if defined(_WIN32)
    const std::string cmd = "cd /d \"" + work.string() + "\" && echo gamv.par| \"" + exe.string() + "\" > gamv.log 2>&1";
#else
    const std::string cmd = "cd \"" + work.string() + "\" && echo gamv.par | \"" + exe.string() + "\" > gamv.log 2>&1";
#endif
    [[maybe_unused]] const int rc = std::system(cmd.c_str());   // gamv.out is checked below
    REQUIRE(fs::exists(work / "gamv.out"));

    ExpVarParams p;
    // Lag limits off the sample spacing (z every 2 m), so float32 rounding in
    // gamv cannot move pairs across a bin limit.
    p.lag_spacing = 4.1;
    p.lag_tol = 2.05;
    p.nlags = 8;
    p.weight_set = "w";
    p.directions = {{0.0, 90.0, 1e21, 0.0, 90.0, 1e21},
                    {30.0, 22.5, 20.0, 0.0, 15.0, 5.0},
                    {120.0, 22.5, 20.0, 0.0, 15.0, 5.0},
                    {30.0, 22.5, 20.0, 20.0, 15.0, 5.0}};
    p.variables = {{var, var, Estimator::Semivariogram, 0.0}};
    JobContext ctx;
    auto ev = registry()->create<IExperimentalEngine>(ids::kDirectional)->compute(ds, p, ctx);
    REQUIRE(ev);
    const auto blocks = test_vw::read_gamv(work / "gamv.out");
    REQUIRE(blocks.size() == 4);
    for (std::size_t id = 0; id < 4; ++id) {
        const auto& c = ev->curves[id];
        const auto& b = blocks[id];
        const bool omni = id == 0;
        INFO("direction " << id);
        REQUIRE(b.lags.size() == c.lags.size() + 1);
        for (std::size_t k = 0; k < c.lags.size(); ++k) {
            const auto& g = b.lags[k + 1];
            const auto& l = c.lags[k];
            INFO("lag " << g.il);
            // gamv counts replicated pairs: np = sum of w_i*w_j (x2 when omni).
            CHECK(static_cast<double>(g.np) == (omni ? 2.0 : 1.0) * l.weight_sum);
            if (g.np == 0) continue;
            CHECK(close(l.value, g.gam, 1e-4, kPrint5));
            CHECK(close(l.head_mean, g.hm, 1e-4, kPrint5));
            CHECK(close(l.tail_mean, g.tm, 1e-4, kPrint5));
        }
    }
}
