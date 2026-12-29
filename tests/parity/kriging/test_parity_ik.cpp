// Parity of native.ik3d with the GSLIB ik3d oracle fixtures (tests/oracle/v1/
// ik3d_*; D46). Each fixture's .par is parsed, mapped to IndicatorKrigeParams +
// IndicatorModelSet, run natively with Ik3DOptions::gslib_compat and compared
// with the stored output (f8.4) node by node. Tolerance 1e-3 (the cross-compiler
// oracle tolerance of tests/oracle/README.md: the same test passes against the
// ifx fixtures on Windows and on Linux, where gfortran builds the programs).
#include "gw/estim/ik3d.hpp"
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
constexpr double kTol = 1e-3;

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
    for (const fs::path& p : {kRoot / "tests/data/gslib" / name, kRoot / "third_party/gslib/data" / name})
        if (fs::exists(p)) return p;
    return {};
}

struct Case {
    Dataset data;
    IndicatorModelSet set;
    IndicatorKrigeParams p;
    GridDef def;
};

Case ik3d_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "ik3d.par");
    REQUIRE(L.size() >= 27);
    REQUIRE(int(nums(L[0])[0]) == 1);   // continuous
    REQUIRE(int(nums(L[1])[0]) == 0);   // grid
    Case c;
    const auto ncut = std::size_t(nums(L[4])[0]);
    const auto thr = nums(L[5]);
    const auto gcdf = nums(L[6]);
    REQUIRE(thr.size() >= ncut);
    c.set.cutoffs.assign(thr.begin(), thr.begin() + std::ptrdiff_t(ncut));
    c.p.global_cdf.assign(gcdf.begin(), gcdf.begin() + std::ptrdiff_t(ncut));
    auto t = geoeas::read(data_file(first_token(L[7])));
    REQUIRE(t);
    const auto cols = nums(L[8]);
    geoeas::PointSpec spec;
    spec.x = std::size_t(cols[0] - 1);
    spec.y = std::size_t(cols[1] - 1);
    if (cols[2] > 0) spec.z = std::size_t(cols[2] - 1);
    spec.variables.push_back(std::size_t(cols[3] - 1));
    auto d = geoeas::to_dataset(*t, spec);
    REQUIRE(d);
    c.data = *d;
    c.p.variable = t->names[std::size_t(cols[3] - 1)];
    const auto trim = nums(L[11]);
    c.p.tmin = trim[0];
    c.p.tmax = trim[1];
    const auto gx = nums(L[15]), gy = nums(L[16]), gz = nums(L[17]);
    c.def.nx = std::int64_t(gx[0]);
    c.def.xmn = gx[1];
    c.def.xsiz = gx[2];
    c.def.ny = std::int64_t(gy[0]);
    c.def.ymn = gy[1];
    c.def.ysiz = gy[2];
    c.def.nz = std::int64_t(gz[0]);
    c.def.zmn = gz[1];
    c.def.zsiz = gz[2];
    const auto nd = nums(L[18]);
    c.p.search.min_data = int(nd[0]);
    c.p.search.max_data = int(nd[1]);
    const auto r = nums(L[19]);
    c.p.search.radii = {r[0], r[1], r[2]};
    const auto a = nums(L[20]);
    c.p.search.angles = {a[0], a[1], a[2]};
    c.p.search.max_per_octant = int(nums(L[21])[0]);
    const auto mik = nums(L[22]);
    c.p.type = int(nums(L[23])[0]) == 0 ? IndicatorKrigeParams::Type::Simple : IndicatorKrigeParams::Type::Ordinary;
    std::size_t pos = 24;
    std::vector<VariogramModel> models;
    for (std::size_t k = 0; k < ncut; ++k) {
        const auto nc = nums(L[pos++]);
        convention::GslibModel gm;
        gm.c0 = nc[1];
        for (int s = 0; s < int(nc[0]); ++s) {
            const auto st = nums(L[pos++]);
            const auto rr = nums(L[pos++]);
            convention::GslibStructure g;
            g.it = int(st[0]);
            g.cc = st[1];
            g.ang1 = st[2];
            g.ang2 = st[3];
            g.ang3 = st[4];
            g.aa_hmax = rr[0];
            g.aa_hmin = rr[1];
            g.aa_vert = rr[2];
            gm.structures.push_back(g);
        }
        auto vm = convention::from_gslib(gm);
        REQUIRE(vm);
        models.push_back(vm->value);
    }
    if (int(mik[0]) == 1) {
        std::size_t best = 0;
        for (std::size_t k = 1; k < ncut; ++k)
            if (std::abs(mik[1] - c.set.cutoffs[k]) < std::abs(mik[1] - c.set.cutoffs[best])) best = k;
        c.set.median_ik = true;
        c.set.models = {models[best]};
    } else {
        c.set.models = models;
    }
    return c;
}

void check_case(const std::string& id) {
    Case c = ik3d_case(id);
    JobContext ctx;
    estim::Ik3DOptions opt;
    opt.gslib_compat = true;
    std::vector<std::string> notes;
    IndicatorKrigeInputs in{&c.data, &c.set};
    auto g = estim::ik3d(in, c.p, c.def, ctx, opt, &notes);
    REQUIRE(g);
    geoeas::ReadOptions ro;
    ro.unest = {-9.9999};
    auto t = geoeas::read(kOracle / id / "ik3d.out", ro);
    REQUIRE(t);
    REQUIRE(t->columns.size() == c.set.cutoffs.size());
    REQUIRE(g->bands.size() == c.set.cutoffs.size());
    REQUIRE(std::int64_t(t->rows()) == c.def.cell_count());
    double worst = 0.0;
    std::size_t nan_mismatch = 0;
    for (std::size_t k = 0; k < g->bands.size(); ++k)
        for (std::size_t i = 0; i < g->bands[k].size(); ++i) {
            const double a = g->bands[k][i], b = t->columns[k][i];
            if (std::isnan(a) != std::isnan(b)) {
                ++nan_mismatch;
                continue;
            }
            if (!std::isnan(a)) worst = std::max(worst, std::abs(a - b));
        }
    std::cout << id << ": largest |native - ik3d| = " << worst << "\n";
    CHECK(nan_mismatch == 0);
    CHECK(worst <= kTol);
    CHECK(g->band_names.front() == indicator_band_name(c.set.cutoffs.front()));
}

}  // namespace

TEST_CASE("native.ik3d reproduces ik3d: full IK, simple kriging with the global cdf", "[parity][ik3d]") {
    check_case("ik3d_full_sk");
}

TEST_CASE("native.ik3d reproduces ik3d: median IK, ordinary kriging, anisotropic model", "[parity][ik3d]") {
    check_case("ik3d_median_ok");
}

TEST_CASE("native.ik3d in double precision with ik3d's neighbour order stays within the oracle tolerance",
          "[parity][ik3d]") {
    for (const char* id : {"ik3d_full_sk", "ik3d_median_ok"}) {
        Case c = ik3d_case(id);
        JobContext ctx;
        IndicatorKrigeInputs in{&c.data, &c.set};
        estim::Ik3DOptions opt;
        opt.tie_order = estim::TieOrder::GslibKt3d;   // only which datum wins a tie at max_data differs otherwise
        auto g = estim::ik3d(in, c.p, c.def, ctx, opt);
        REQUIRE(g);
        geoeas::ReadOptions ro;
        ro.unest = {-9.9999};
        auto t = geoeas::read(kOracle / id / "ik3d.out", ro);
        REQUIRE(t);
        double worst = 0.0;
        for (std::size_t k = 0; k < g->bands.size(); ++k)
            for (std::size_t i = 0; i < g->bands[k].size(); ++i)
                if (std::isfinite(g->bands[k][i]) && std::isfinite(t->columns[k][i]))
                    worst = std::max(worst, std::abs(g->bands[k][i] - t->columns[k][i]));
        INFO(id);
        CHECK(worst <= kTol);
    }
}
