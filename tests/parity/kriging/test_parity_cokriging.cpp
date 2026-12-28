// Parity of native.cokrige3d with the GSLIB cokb3d oracle fixtures
// (tests/oracle/v1/cokb3d_*; leftovers round, item 3). Each fixture's .par is
// parsed, mapped to CokrigeParams + CoregionalizationModel (or Markov model 1),
// run natively with Cokrige3DOptions::gslib_compat and compared with the stored
// output (f12.4) node by node. Plus analytic cases: a secondary uncorrelated
// with the primary (zero cross-covariance) and simple cokriging with ρ = 0
// reduce to kriging of the primary alone (native.krige3d).
#include "gw/estim/cokrige3d.hpp"
#include "gw/estim/krige3d.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

const fs::path kOracle = GW_ORACLE_V1_DIR;
const fs::path kRoot = GW_REPO_ROOT;

std::vector<std::string> par_lines(const fs::path& p) {
    std::ifstream in(p);
    std::vector<std::string> lines;
    std::string l;
    bool started = false;
    while (std::getline(in, l)) {
        if (!started) {
            started = l.find("START OF PARAMETERS") != std::string::npos;
            continue;
        }
        lines.push_back(l);
    }
    return lines;
}

std::vector<double> nums(const std::string& line) {
    std::string s = line.substr(0, line.find('\\'));
    for (auto& c : s)
        if (c == ',') c = ' ';
    std::istringstream is(s);
    std::vector<double> v;
    double d;
    while (is >> d) v.push_back(d);
    return v;
}

std::string first_token(const std::string& line) {
    std::istringstream is(line);
    std::string t;
    is >> t;
    return t;
}

fs::path data_file(const std::string& name) {
    for (const fs::path& p : {kRoot / "third_party/gslib/data" / name, kRoot / "tests/data/gslib" / name})
        if (fs::exists(p)) return p;
    return {};
}

// One "i j / nst c0 / (it cc ang1 ang2 ang3 / a_hmax a_hmin a_vert) x nst" block.
VariogramModel read_block(const std::vector<std::string>& L, std::size_t& pos, int& vi, int& vj) {
    const auto ij = nums(L[pos++]);
    vi = int(ij[0]);
    vj = int(ij[1]);
    const auto nc = nums(L[pos++]);
    convention::GslibModel gm;
    gm.c0 = nc[1];
    for (int k = 0; k < int(nc[0]); ++k) {
        const auto a = nums(L[pos++]);
        const auto r = nums(L[pos++]);
        convention::GslibStructure s;
        s.it = int(a[0]);
        s.cc = a[1];
        s.ang1 = a[2];
        s.ang2 = a[3];
        s.ang3 = a[4];
        s.aa_hmax = r[0];
        s.aa_hmin = r[1];
        s.aa_vert = r[2];
        gm.structures.push_back(s);
    }
    auto um = convention::from_gslib(gm, false);
    REQUIRE(um);
    return um->value;
}

struct Case {
    Dataset data;
    CoregionalizationModel lmc;
    VariogramModel primary_model;
    CokrigeParams p;
    GridDef def;
    std::shared_ptr<Grid> secondary;
    std::vector<double> est, var;   // oracle
};

Case cokb3d_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "cokb3d.par");
    REQUIRE(L.size() >= 31);
    Case c;
    const int nvr = int(nums(L[1])[0]);
    const auto cols = nums(L[2]);
    auto t = geoeas::read(data_file(first_token(L[0])));
    REQUIRE(t);
    geoeas::PointSpec spec;
    spec.x = std::size_t(cols[0] - 1);
    spec.y = std::size_t(cols[1] - 1);
    if (cols[2] > 0) spec.z = std::size_t(cols[2] - 1);
    std::vector<std::string> names;
    for (int k = 0; k < nvr; ++k) {
        spec.variables.push_back(std::size_t(cols[3 + std::size_t(k)] - 1));
        names.push_back(t->names[std::size_t(cols[3 + std::size_t(k)] - 1)]);
    }
    auto d = geoeas::to_dataset(*t, spec);
    REQUIRE(d);
    c.data = *d;
    c.p.primary = names[0];
    c.p.secondaries.assign(names.begin() + 1, names.end());
    const auto trim = nums(L[3]);
    c.p.tmin = trim[0];
    c.p.tmax = trim[1];
    const bool coloc = int(nums(L[4])[0]) == 1;
    c.p.mode = coloc ? CokrigeParams::Mode::Collocated : CokrigeParams::Mode::Full;
    const auto gx = nums(L[13]), gy = nums(L[14]), gz = nums(L[15]);
    c.def.nx = std::int64_t(gx[0]);
    c.def.xmn = gx[1];
    c.def.xsiz = gx[2];
    c.def.ny = std::int64_t(gy[0]);
    c.def.ymn = gy[1];
    c.def.ysiz = gy[2];
    c.def.nz = std::int64_t(gz[0]);
    c.def.zmn = gz[1];
    c.def.zsiz = gz[2];
    const auto dis = nums(L[16]);
    c.p.block_discretization = {int(dis[0]), int(dis[1]), int(dis[2])};
    const auto nd = nums(L[17]);
    c.p.search.min_data = int(nd[0]);
    c.p.search.max_data = int(nd[1]);
    c.p.max_secondary = int(nd[2]);
    const auto rp = nums(L[18]);
    c.p.search.radii = {rp[0], rp[1], rp[2]};
    const auto ang = nums(L[20]);
    c.p.search.angles = {ang[0], ang[1], ang[2]};
    const int ktype = int(nums(L[21])[0]);
    c.p.type = ktype == 0 ? CokrigeParams::Type::Simple
                          : (ktype == 1 ? CokrigeParams::Type::OrdinaryStandardized
                                        : CokrigeParams::Type::OrdinaryTraditional);
    const auto means = nums(L[22]);
    const std::size_t nmeans = coloc ? 2 : std::size_t(nvr);
    c.p.means.assign(means.begin(), means.begin() + std::ptrdiff_t(nmeans));
    const int imodel = int(nums(L[23])[0]);
    c.p.correlation = nums(L[24])[0];
    c.p.secondary_variance = nums(L[25])[0];
    std::size_t pos = 27;
    if (imodel == 1) {
        c.p.model = CokrigeParams::Model::MarkovModel1;
        int i = 0, j = 0;
        c.primary_model = read_block(L, pos, i, j);
    } else {
        REQUIRE(imodel == 3);
        const std::size_t n = coloc ? 2 : std::size_t(nvr);
        c.lmc.variables = names;
        if (coloc) c.lmc.variables.push_back("secondary");
        c.lmc.models.assign(n, std::vector<VariogramModel>(n));
        while (pos + 1 < L.size() && nums(L[pos]).size() >= 2) {
            int i = 0, j = 0;
            auto m = read_block(L, pos, i, j);
            c.lmc.models[std::size_t(i - 1)][std::size_t(j - 1)] = m;
            c.lmc.models[std::size_t(j - 1)][std::size_t(i - 1)] = m;
        }
    }
    if (coloc) {
        auto st = geoeas::read(data_file(first_token(L[5])));
        REQUIRE(st);
        const std::size_t icol = std::size_t(nums(L[6])[0] - 1);
        auto g = std::make_shared<Grid>();
        g->def = c.def;
        g->band_names = {"secondary"};
        g->bands.push_back(st->columns.at(icol));
        REQUIRE(std::int64_t(g->bands[0].size()) == c.def.cell_count());
        c.secondary = g;
    }
    // Oracle output.
    std::ifstream out(kOracle / id / "cokb3d.out");
    std::string line;
    for (int k = 0; k < 4; ++k) std::getline(out, line);
    double e = 0, v = 0;
    while (out >> e >> v) {
        c.est.push_back(e);
        c.var.push_back(v);
    }
    REQUIRE(std::int64_t(c.est.size()) == c.def.cell_count());
    return c;
}

struct Diff {
    double est = 0, var = 0;
    std::size_t unest_mismatch = 0, n = 0;
};

Diff compare(const Case& c, const Grid& g) {
    Diff d;
    for (std::size_t i = 0; i < c.est.size(); ++i) {
        const double e = g.bands[0][i], v = g.bands[1][i];
        const bool gu = c.est[i] == -999.0;
        if (gu != !std::isfinite(e)) {
            ++d.unest_mismatch;
            continue;
        }
        if (gu) continue;
        ++d.n;
        d.est = std::max(d.est, std::abs(e - c.est[i]));
        d.var = std::max(d.var, std::abs(v - c.var[i]) / std::max(1.0, std::abs(c.var[i])));
    }
    return d;
}

Grid run_native(const Case& c, bool compat, estim::TieOrder tie = estim::TieOrder::DataIndex) {
    CokrigeInputs in;
    in.data = &c.data;
    in.lmc = &c.lmc;
    in.primary_model = &c.primary_model;
    in.secondary_grid = c.secondary;
    JobContext ctx;
    estim::Cokrige3DOptions opt;
    opt.gslib_compat = compat;
    opt.tie_order = tie;
    std::vector<std::string> notes;
    auto g = estim::cokrige3d(in, c.p, c.def, ctx, opt, &notes);
    REQUIRE(g);
    return *g;
}

}  // namespace

// cokb3d writes f12.4 (half a unit = 5e-5): estimates must agree to 1e-4, variances
// to 1e-5 relative (measured: 5.2e-5 and 2.5e-6).
TEST_CASE("native.cokrige3d reproduces cokb3d (full LMC cokriging, standardized OK)", "[parity][cokriging]") {
    for (const char* id : {"cokb3d_lmc_ok", "cokb3d_lmc_oktrad"}) {
        INFO(id);
        const Case c = cokb3d_case(id);
        REQUIRE(c.lmc.validate().has_value());
        const Grid g = run_native(c, true);
        const Diff d = compare(c, g);
        std::cout << id << ": " << d.n << " nodes, max |est diff| " << d.est << ", max rel var diff " << d.var
                  << ", unestimated mismatches " << d.unest_mismatch << "\n";
        CHECK(d.unest_mismatch == 0);
        CHECK(d.n > 2000);
        CHECK(d.est <= 1e-4);
        CHECK(d.var <= 1e-5);
        // Native defaults (data-index tie order, double precision, μ·C11(0) in the variance).
        const Grid n = run_native(c, false);
        const Diff dn = compare(c, n);
        std::cout << id << " native defaults: max |est diff| " << dn.est << ", max rel var diff " << dn.var << "\n";
        // With GSLIB's tie order the estimates agree; the variance differs only by the
        // Lagrange term (native: μ·C11(0); cokb3d: μ, and every multiplier for ktype 2).
        const Grid t = run_native(c, false, estim::TieOrder::GslibKt3d);
        const Diff dt = compare(c, t);
        std::cout << id << " native, GSLIB tie order: max |est diff| " << dt.est << "\n";
        CHECK(dt.est <= 1e-4);
    }
}

TEST_CASE("native.cokrige3d against cokb3d collocated Markov model 1", "[parity][cokriging]") {
    const Case c = cokb3d_case("cokb3d_coloc_mm1");
    const Grid g = run_native(c, true);
    const Diff d = compare(c, g);
    std::cout << "cokb3d_coloc_mm1: " << d.n << " nodes, max |est diff| " << d.est << ", max rel var diff " << d.var
              << ", unestimated mismatches " << d.unest_mismatch << "\n";
    CHECK(d.unest_mismatch == 0);
    CHECK(d.est <= 1e-4);
    CHECK(d.var <= 1e-5);
}

TEST_CASE("cokriging with an uncorrelated secondary is kriging of the primary", "[cokriging][analytic]") {
    Case c = cokb3d_case("cokb3d_lmc_ok");
    // Zero cross-covariance: the secondary data get zero weight under the traditional
    // constraints (Σ w_sec = 0) and simple cokriging; the primary weights are OK / SK.
    c.lmc.models[0][1] = c.lmc.models[1][0] = VariogramModel{};
    c.lmc.models[0][1].structures = c.lmc.models[0][0].structures;
    for (auto& s : c.lmc.models[0][1].structures) s.sill = 0.0;
    c.lmc.models[1][0] = c.lmc.models[0][1];
    REQUIRE(c.lmc.validate().has_value());
    c.p.search.max_data = 12;
    c.p.max_secondary = 12;
    for (auto type : {CokrigeParams::Type::OrdinaryTraditional, CokrigeParams::Type::Simple}) {
        c.p.type = type;
        const Grid g = run_native(c, false);
        KrigeParams kp;
        kp.type = type == CokrigeParams::Type::Simple ? KrigeParams::Type::Simple : KrigeParams::Type::Ordinary;
        kp.simple_mean = c.p.means[0];
        kp.variable = c.p.primary;
        kp.search = c.p.search;
        JobContext ctx;
        auto k = estim::krige3d(c.data, c.lmc.models[0][0], kp, c.def, ctx);
        REQUIRE(k);
        std::size_t n = 0;
        for (std::size_t i = 0; i < g.bands[0].size(); ++i) {
            if (!std::isfinite(g.bands[0][i]) || !std::isfinite(k->bands[0][i])) continue;
            ++n;
            CHECK(std::abs(g.bands[0][i] - k->bands[0][i]) < 1e-9 * std::max(1.0, std::abs(k->bands[0][i])));
            CHECK(std::abs(g.bands[1][i] - k->bands[1][i]) < 1e-9 * std::max(1.0, std::abs(k->bands[1][i])));
        }
        CHECK(n > 2000);
    }
}

TEST_CASE("collocated simple cokriging with rho = 0 is simple kriging", "[cokriging][analytic]") {
    Case c = cokb3d_case("cokb3d_coloc_mm1");
    c.p.correlation = 0.0;
    const Grid g = run_native(c, false);
    KrigeParams kp;
    kp.type = KrigeParams::Type::Simple;
    kp.simple_mean = c.p.means[0];
    kp.variable = c.p.primary;
    kp.search = c.p.search;
    JobContext ctx;
    auto k = estim::krige3d(c.data, c.primary_model, kp, c.def, ctx);
    REQUIRE(k);
    std::size_t n = 0;
    for (std::size_t i = 0; i < g.bands[0].size(); ++i) {
        if (!std::isfinite(g.bands[0][i]) || !std::isfinite(k->bands[0][i])) continue;
        ++n;
        CHECK(std::abs(g.bands[0][i] - k->bands[0][i]) < 1e-9 * std::max(1.0, std::abs(k->bands[0][i])));
        CHECK(std::abs(g.bands[1][i] - k->bands[1][i]) < 1e-9 * std::max(1.0, std::abs(k->bands[1][i])));
    }
    CHECK(n > 2000);
}

TEST_CASE("cokriging refuses a non-PSD LMC and a model/request mismatch", "[cokriging]") {
    Case c = cokb3d_case("cokb3d_lmc_ok");
    c.lmc.models[0][1].structures[0].sill = 40.0;   // 40² > 30·14
    c.lmc.models[1][0] = c.lmc.models[0][1];
    CokrigeInputs in;
    in.data = &c.data;
    in.lmc = &c.lmc;
    JobContext ctx;
    auto r = estim::cokrige3d(in, c.p, c.def, ctx);
    REQUIRE_FALSE(r);
    CHECK(detail_code(r.error()) == convention::kLmcNotPsd);
    c = cokb3d_case("cokb3d_lmc_ok");
    c.p.secondaries.push_back(c.p.primary);
    in.lmc = &c.lmc;
    auto r2 = estim::cokrige3d(in, c.p, c.def, ctx);
    REQUIRE_FALSE(r2);
    CHECK(detail_code(r2.error()) == estim::kCokrigeModel);
}
