// Parity of native.krige3d with the GSLIB oracle fixtures (tests/oracle/v1):
// kt3d x7 (2D/3D, SK/OK, rotated anisotropy, octant search, blocks, cross-
// validation) and kb2d x3. The .par file of each fixture is parsed, mapped to
// KrigeParams / VariogramModel (GSLIB -> unified converter), run natively and
// compared with the stored output at oracle precision (E16: one unit in the
// last printed digit, i.e. 0.001 for kt3d f9.3 / kb2d f8.3 / xval f12.3).
#include "gw/estim/krige3d.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

const fs::path kOracle = GW_ORACLE_V1_DIR;
const fs::path kRoot = GW_REPO_ROOT;
constexpr double kTol = 0.001 + 1e-7;   // one unit of the last printed digit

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

struct Case {
    Dataset data;
    VariogramModel model;
    KrigeParams kp;
    GridDef def;
    int koption = 0;
};

Dataset load(const std::string& file, int ix, int iy, int iz, int ivr, std::string& variable, int iextv = 0,
             std::optional<std::string>* secondary = nullptr) {
    auto t = geoeas::read(data_file(file));
    REQUIRE(t);
    geoeas::PointSpec spec;
    spec.x = static_cast<std::size_t>(ix - 1);
    spec.y = static_cast<std::size_t>(iy - 1);
    if (iz > 0) spec.z = static_cast<std::size_t>(iz - 1);
    spec.variables = {static_cast<std::size_t>(ivr - 1)};
    variable = t->names[static_cast<std::size_t>(ivr - 1)];
    if (iextv > 0 && secondary) {   // services M10: the drift / local mean at the data
        spec.variables.push_back(static_cast<std::size_t>(iextv - 1));
        *secondary = t->names[static_cast<std::size_t>(iextv - 1)];
    }
    auto d = geoeas::to_dataset(*t, spec);
    REQUIRE(d);
    return *d;
}

VariogramModel model_of(const std::vector<std::string>& lines, std::size_t pos, convention::par::Shape shape,
                        bool is2d) {
    auto gm = convention::par::read_lines(lines, pos, shape);
    REQUIRE(gm);
    auto um = convention::from_gslib(*gm, is2d);
    REQUIRE(um);
    return um->value;
}

Case kt3d_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "kt3d.par");
    REQUIRE(L.size() >= 25);
    Case c;
    const auto cols = nums(L[1]);
    const auto kt = nums(L[17]);
    const int ktype = int(kt[0]);
    c.data = load(first_token(L[0]), int(cols[0]), int(cols[1]), int(cols[2]), int(cols[3]), c.kp.variable,
                  ktype >= 2 ? int(cols[4]) : 0, &c.kp.external_drift_variable);
    const auto trim = nums(L[2]);
    c.kp.tmin = trim[0];
    c.kp.tmax = trim[1];
    c.koption = int(nums(L[3])[0]);
    const auto gx = nums(L[9]), gy = nums(L[10]), gz = nums(L[11]);
    c.def.nx = std::int64_t(gx[0]);
    c.def.xmn = gx[1];
    c.def.xsiz = gx[2];
    c.def.ny = std::int64_t(gy[0]);
    c.def.ymn = gy[1];
    c.def.ysiz = gy[2];
    c.def.nz = std::int64_t(gz[0]);
    c.def.zmn = gz[1];
    c.def.zsiz = gz[2];
    const auto dis = nums(L[12]);
    c.kp.block_discretization = {int(dis[0]), int(dis[1]), int(dis[2])};
    const auto nd = nums(L[13]);
    c.kp.search.min_data = int(nd[0]);
    c.kp.search.max_data = int(nd[1]);
    c.kp.search.max_per_octant = int(nums(L[14])[0]);
    const auto rad = nums(L[15]), ang = nums(L[16]);
    c.kp.search.radii = {rad[0], rad[1], rad[2]};
    c.kp.search.angles = {ang[0], ang[1], ang[2]};
    c.kp.type = ktype == 0 ? KrigeParams::Type::Simple : KrigeParams::Type::Ordinary;
    c.kp.simple_mean = kt[1];
    const auto dr = nums(L[18]);
    for (std::size_t i = 0; i < 9; ++i) c.kp.drift_terms[i] = dr[i] != 0.0;
    if (ktype == 1 && std::any_of(dr.begin(), dr.end(), [](double v) { return v != 0.0; }))
        c.kp.type = KrigeParams::Type::UniversalDrift;
    if (ktype >= 2) {   // services M10: ktype 2 = LVM, 3 = KED; extfl column iextve on the grid
        c.kp.type = ktype == 3 ? KrigeParams::Type::ExternalDrift : KrigeParams::Type::NonStationarySimple;
        if (ktype == 2) c.kp.drift_terms = {};
        auto t = geoeas::read(data_file(first_token(L[20])));
        REQUIRE(t);
        const auto col = static_cast<std::size_t>(nums(L[21])[0]) - 1;
        REQUIRE(col < t->columns.size());
        auto g = std::make_shared<Grid>();
        g->def = c.def;
        g->band_names = {"drift"};
        g->bands = {t->columns[col]};
        REQUIRE(g->bands[0].size() == static_cast<std::size_t>(c.def.cell_count()));
        c.kp.drift_grid = g;
    }
    c.model = model_of(L, 22, convention::par::Shape::Gslib3d2Line, false);
    c.kp.output_variance = true;
    return c;
}

Case kb2d_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "kb2d.par");
    REQUIRE(L.size() >= 14);
    Case c;
    const auto cols = nums(L[1]);
    c.data = load(first_token(L[0]), int(cols[0]), int(cols[1]), 0, int(cols[2]), c.kp.variable);
    const auto trim = nums(L[2]);
    c.kp.tmin = trim[0];
    c.kp.tmax = trim[1];
    const auto gx = nums(L[6]), gy = nums(L[7]);
    c.def.nx = std::int64_t(gx[0]);
    c.def.xmn = gx[1];
    c.def.xsiz = gx[2];
    c.def.ny = std::int64_t(gy[0]);
    c.def.ymn = gy[1];
    c.def.ysiz = gy[2];
    const auto dis = nums(L[8]);
    c.kp.block_discretization = {int(dis[0]), int(dis[1]), 1};
    const auto nd = nums(L[9]);
    c.kp.search.min_data = int(nd[0]);
    c.kp.search.max_data = int(nd[1]);
    const double r = nums(L[10])[0];
    c.kp.search.radii = {r, r, r};
    const auto kt = nums(L[11]);
    c.kp.type = int(kt[0]) == 0 ? KrigeParams::Type::Simple : KrigeParams::Type::Ordinary;
    c.kp.simple_mean = kt[1];
    c.model = model_of(L, 12, convention::par::Shape::Gslib2d1Line, true);
    c.kp.output_variance = true;
    return c;
}

// GeoEAS output columns (-999 = unestimated -> NaN).
std::vector<std::vector<double>> read_out(const fs::path& p) {
    auto t = geoeas::read(p);
    REQUIRE(t);
    auto cols = t->columns;
    for (auto& c : cols)
        for (auto& v : c)
            if (v == -999.0) v = std::nan("");
    return cols;
}

struct Stats {
    std::size_t n = 0, mismatches = 0, nan_mismatch = 0;
    double max_diff = 0.0;
};

void compare(const char* what, const std::vector<double>& ours, const std::vector<double>& ref, Stats& st) {
    REQUIRE(ours.size() == ref.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
        ++st.n;
        const bool a = std::isnan(ours[i]), b = std::isnan(ref[i]);
        if (a || b) {
            if (a != b) {
                ++st.nan_mismatch;
                if (st.nan_mismatch <= 5) std::cout << "  " << what << " [" << i << "] NaN mismatch: ours " << ours[i]
                                                    << " ref " << ref[i] << "\n";
            }
            continue;
        }
        const double d = std::abs(ours[i] - ref[i]);
        st.max_diff = std::max(st.max_diff, d);
        if (d > kTol) {
            ++st.mismatches;
            if (st.mismatches <= 10)
                std::cout << "  " << what << " [" << i << "] ours " << ours[i] << " ref " << ref[i] << "\n";
        }
    }
}

void run_grid_case(const std::string& id, const Case& c, const std::string& outname, estim::TieOrder order) {
    JobContext ctx;
    std::vector<std::string> notes;
    estim::Krige3DOptions opt;
    opt.tie_order = order;
    auto g = estim::krige3d(c.data, c.model, c.kp, c.def, ctx, opt, &notes);
    REQUIRE(g);
    const auto ref = read_out(kOracle / id / outname);
    REQUIRE(ref.size() >= 2);
    Stats se, sv;
    compare("estimate", g->bands[0], ref[0], se);
    compare("variance", g->bands[1], ref[1], sv);
    std::cout << id << ": " << se.n << " nodes; estimate max |d| " << se.max_diff << " (" << se.mismatches
              << " > tol), variance max |d| " << sv.max_diff << " (" << sv.mismatches << " > tol), NaN mismatches "
              << se.nan_mismatch + sv.nan_mismatch << "\n";
    CHECK(se.mismatches == 0);
    CHECK(sv.mismatches == 0);
    CHECK(se.nan_mismatch == 0);
    CHECK(sv.nan_mismatch == 0);
}

}  // namespace

TEST_CASE("kt3d parity: grid fixtures", "[parity][kt3d]") {
    for (const std::string id : {"kt3d_2d_ok", "kt3d_2d_sk_aniso", "kt3d_2d_ok_block", "kt3d_3d_ok_rot",
                                 "kt3d_3d_sk_rot", "kt3d_3d_ok_block"}) {
        SECTION(id) {
            const Case c = kt3d_case(id);
            REQUIRE(c.koption == 0);
            run_grid_case(id, c, "kt3d.out", estim::TieOrder::GslibKt3d);
        }
    }
}

// Services M10: external drift (ktype 3, also with a linear trend) and a locally
// varying mean (ktype 2) against kt3d with the gridded drift file (GW-ADAPT kt3d.f).
TEST_CASE("kt3d parity: external drift and locally varying mean", "[parity][kt3d][drift]") {
    for (const std::string id : {"kt3d_2d_ked", "kt3d_2d_ked_lin", "kt3d_2d_lvm"}) {
        SECTION(id) {
            const Case c = kt3d_case(id);
            REQUIRE(c.koption == 0);
            REQUIRE(c.kp.drift_grid);
            run_grid_case(id, c, "kt3d.out", estim::TieOrder::GslibKt3d);
        }
    }
}

TEST_CASE("kt3d parity: external drift cross-validation", "[parity][kt3d][drift]") {
    const std::string id = "kt3d_2d_ked_xval";
    const Case c = kt3d_case(id);
    REQUIRE(c.koption == 1);
    REQUIRE(c.kp.type == KrigeParams::Type::ExternalDrift);
    JobContext ctx;
    estim::Krige3DOptions opt;
    opt.tie_order = estim::TieOrder::GslibKt3d;
    opt.superblock_grid = c.def;
    auto cv = estim::krige3d_cross_validate(c.data, c.model, c.kp, ctx, opt);
    REQUIRE(cv);
    const auto ref = read_out(kOracle / id / "kt3d.out");
    REQUIRE(ref.size() == 7);
    REQUIRE(cv->rows.size() == ref[0].size());
    Stats se, sv;
    compare("estimate", cv->estimate, ref[4], se);
    compare("variance", cv->variance, ref[5], sv);
    std::cout << id << ": " << se.n << " points; estimate max |d| " << se.max_diff << " (" << se.mismatches
              << "), variance max |d| " << sv.max_diff << " (" << sv.mismatches << ")\n";
    CHECK(se.mismatches == 0);
    CHECK(sv.mismatches == 0);
    CHECK(se.nan_mismatch + sv.nan_mismatch == 0);
}

TEST_CASE("kt3d parity: cross-validation", "[parity][kt3d]") {
    const std::string id = "kt3d_2d_xval";
    const Case c = kt3d_case(id);
    REQUIRE(c.koption == 1);
    JobContext ctx;
    estim::Krige3DOptions opt;
    opt.tie_order = estim::TieOrder::GslibKt3d;
    opt.superblock_grid = c.def;
    auto cv = estim::krige3d_cross_validate(c.data, c.model, c.kp, ctx, opt);
    REQUIRE(cv);
    const auto ref = read_out(kOracle / id / "kt3d.out");
    REQUIRE(ref.size() == 7);
    REQUIRE(cv->rows.size() == ref[0].size());
    std::vector<double> truth(cv->rows.size());
    for (std::size_t i = 0; i < cv->rows.size(); ++i) {
        REQUIRE(cv->rows[i] == i);
        truth[i] = cv->true_value[i];
    }
    Stats st, se, sv;
    compare("true", truth, ref[3], st);
    compare("estimate", cv->estimate, ref[4], se);
    compare("variance", cv->variance, ref[5], sv);
    std::cout << id << ": " << se.n << " points; estimate max |d| " << se.max_diff << " (" << se.mismatches
              << "), variance max |d| " << sv.max_diff << " (" << sv.mismatches << ")\n";
    CHECK(st.mismatches == 0);
    CHECK(se.mismatches == 0);
    CHECK(sv.mismatches == 0);
    CHECK(se.nan_mismatch + sv.nan_mismatch == 0);
}

TEST_CASE("kb2d parity", "[parity][kb2d]") {
    for (const std::string id : {"kb2d_ok", "kb2d_ok_block", "kb2d_sk_aniso"}) {
        SECTION(id) {
            const Case c = kb2d_case(id);
            run_grid_case(id, c, "kb2d.out", estim::TieOrder::GslibKb2d);
        }
    }
}

// With the native order (ties by data index) the 3D fixtures (no exact ties)
// still match, and every 2D node that differs has data at exactly the same
// search distance on both sides of the max_data boundary.
TEST_CASE("native tie order differs from kt3d only at distance ties", "[parity][kt3d]") {
    for (const std::string id : {"kt3d_2d_ok", "kt3d_2d_ok_block", "kt3d_3d_ok_rot", "kt3d_3d_sk_rot"}) {
        SECTION(id) {
            const Case c = kt3d_case(id);
            JobContext ctx;
            auto g = estim::krige3d(c.data, c.model, c.kp, c.def, ctx);
            REQUIRE(g);
            const auto ref = read_out(kOracle / id / "kt3d.out");
            // Neighbour candidates without the max_data cap.
            std::vector<double> x, y, z;
            const auto& cols = c.data.columns;
            const auto col = [&](ColumnRole r) { return &cols[c.data.roles.at(r).front()]; };
            x = col(ColumnRole::X)->values;
            y = col(ColumnRole::Y)->values;
            z = c.data.roles.count(ColumnRole::Z) ? col(ColumnRole::Z)->values : std::vector<double>(x.size(), 0.0);
            SearchParams all = c.kp.search;
            all.max_data = static_cast<int>(x.size());
            all.max_per_octant = 0;
            auto s = estim::NeighborSearch::create(x, y, z, all);
            REQUIRE(s);
            estim::NeighborSearch::Scratch sc;
            std::vector<estim::Neighbor> nb;
            std::size_t differ = 0, untied = 0;
            for (std::size_t i = 0; i < ref[0].size(); ++i) {
                if (std::isnan(ref[0][i]) || std::abs(g->bands[0][i] - ref[0][i]) <= kTol) continue;
                ++differ;
                const auto ix = std::int64_t(i) % c.def.nx, iy = (std::int64_t(i) / c.def.nx) % c.def.ny,
                           iz = std::int64_t(i) / (c.def.nx * c.def.ny);
                s->find(c.def.xmn + double(ix) * c.def.xsiz, c.def.ymn + double(iy) * c.def.ysiz,
                        c.def.zmn + double(iz) * c.def.zsiz, nb, sc);
                const auto k = static_cast<std::size_t>(c.kp.search.max_data);
                if (c.kp.search.max_per_octant > 0 || nb.size() <= k ||
                    static_cast<float>(nb[k - 1].sqdist) != static_cast<float>(nb[k].sqdist))
                    ++untied;
            }
            std::cout << id << " (native order): " << differ << " nodes differ from kt3d, " << untied
                      << " without a tie at the boundary\n";
            CHECK(untied == 0);
            if (id.find("_3d_") != std::string::npos) CHECK(differ == 0);
        }
    }
}
