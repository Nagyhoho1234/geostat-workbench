// vmodel parity (docs/plan.md §3.5 row 2, GSLIB tolerance class).
//
//  1. Oracle fixtures tests/oracle/v1/vmodel_* (WS2): parse vmodel.par with the
//     .par helpers, convert with from_gslib, compare gamma with vmodel.var.
//  2. Live: random models written with the .par helpers, run through the
//     vmodel executable (GW_VMODEL_EXE env var, else the CMake default).
//  Both parts skip when their input is absent.
//
// GSLIB quirk (documented, not reproduced): cova3 evaluates the power model as
// cov = cmax − cc·h^aa with cmax = c0 + Σ cc(non-power) + PMX, so vmodel's
// γ = maxcov − cov loses the nugget and every non-power sill above zero lag
// whenever the model contains a power structure. The Workbench implements the
// method (γ = nugget + Σ structures); for such models the oracle value is
// compared with γ − (c0 + Σ cc(non-power)). Models with more than one power
// structure are not compared (cmax enters once per power structure).
#include "convention/par_variogram.hpp"
#include "variogram_test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::convention;
namespace fs = std::filesystem;
namespace par = gw::convention::par;

namespace {

struct Direction {
    double azm, dip, lag;
};
struct VmodelCase {
    std::vector<Direction> dirs;
    int nlag = 0;
    GslibModel model;
};
struct Row {
    int dir, il;
    double h, gam;
};

std::vector<std::string> read_text(const fs::path& p) {
    std::ifstream in(p);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    return lines;
}

// vmodel.par: after "START": outfl / ndir nlag / ndir × (azm dip lag) / variogram block.
bool parse_par(const std::vector<std::string>& lines, VmodelCase& c) {
    std::size_t pos = 0;
    while (pos < lines.size() && lines[pos].rfind("START", 0) != 0) ++pos;
    pos += 2;  // START line, output file
    if (pos >= lines.size()) return false;
    std::istringstream nd(lines[pos++]);
    int ndir = 0;
    nd >> ndir >> c.nlag;
    for (int i = 0; i < ndir && pos < lines.size(); ++i) {
        std::istringstream d(lines[pos++]);
        Direction dir{};
        d >> dir.azm >> dir.dip >> dir.lag;
        c.dirs.push_back(dir);
    }
    auto m = par::read_lines(lines, pos, par::Shape::Gslib3d2Line);
    if (!m) return false;
    c.model = *m;
    return static_cast<int>(c.dirs.size()) == ndir;
}

std::vector<Row> parse_var(const std::vector<std::string>& lines) {
    std::vector<Row> rows;
    int dir = 0;
    for (const auto& l : lines) {
        if (l.find("Direction") != std::string::npos) {
            dir = std::atoi(l.substr(l.find(':') + 1).c_str());
            continue;
        }
        std::istringstream s(l);
        Row r{dir, 0, 0, 0};
        if (s >> r.il >> r.h >> r.gam) rows.push_back(r);
    }
    return rows;
}

// Compares every vmodel row with the unified model; returns the number of rows checked.
int compare(const VmodelCase& c, const std::vector<Row>& rows, const std::string& label) {
    auto u = from_gslib(c.model);
    REQUIRE(u.has_value());
    int npow = 0;
    double offset = c.model.c0, maxcov = c.model.c0;
    for (const auto& s : c.model.structures) {
        if (s.it == 4) {
            ++npow;
            maxcov += 999.0;
        } else {
            offset += s.cc;
            maxcov += s.cc;
        }
    }
    if (npow > 1) return 0;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    int checked = 0;
    std::vector<int> seen(c.dirs.size() + 1, 0);
    for (const auto& r : rows) {
        REQUIRE(r.dir >= 1);
        REQUIRE(r.dir <= static_cast<int>(c.dirs.size()));
        const auto& d = c.dirs[static_cast<std::size_t>(r.dir - 1)];
        // vmodel prints il = 1 twice: at zero lag and at 1e-4 of the first lag.
        const bool tiny = r.il == 1 && seen[static_cast<std::size_t>(r.dir)]++ == 1;
        const double t = tiny ? 1e-4 : static_cast<double>(r.il - 1);
        const double ux = std::sin(d.azm * kDeg) * std::cos(d.dip * kDeg);
        const double uy = std::cos(d.azm * kDeg) * std::cos(d.dip * kDeg);
        const double uz = std::sin(d.dip * kDeg);
        const double x = ux * d.lag * t, y = uy * d.lag * t, z = uz * d.lag * t;
        double want = u->value.gamma(x, y, z);
        if (npow == 1 && t > 0) want -= offset;  // GSLIB power quirk, see file comment
        // GSLIB class: relative 1e-4 or half the last printed digit (f12.5),
        // plus single-precision cancellation in maxcov − cov.
        const double tol = std::max(1e-4 * std::abs(want), 5e-6) + 8.0 * FLT_EPSILON * maxcov;
        INFO(label << " dir " << r.dir << " il " << r.il << (tiny ? " (1e-4 lag)" : "") << " vmodel " << r.gam
                   << " unified " << want);
        CHECK(std::abs(r.gam - want) <= tol);
        ++checked;
    }
    return checked;
}

fs::path repo_oracle_dir() { return fs::path(GW_ORACLE_V1_DIR); }

}  // namespace

TEST_CASE("vmodel oracle fixtures (WS2 v1)", "[variogram][parity][vmodel]") {
    const auto dir = repo_oracle_dir();
    if (!fs::exists(dir)) SKIP("oracle fixtures not present: " << dir.string());
    int cases = 0;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (!e.is_directory() || e.path().filename().string().rfind("vmodel", 0) != 0) continue;
        const auto par_file = e.path() / "vmodel.par";
        const auto var_file = e.path() / "vmodel.var";
        if (!fs::exists(par_file) || !fs::exists(var_file)) continue;
        VmodelCase c;
        REQUIRE(parse_par(read_text(par_file), c));
        const auto rows = parse_var(read_text(var_file));
        REQUIRE(rows.size() == c.dirs.size() * static_cast<std::size_t>(c.nlag + 2));
        const int n = compare(c, rows, e.path().filename().string());
        INFO(e.path().filename().string());
        CHECK(n > 0);
        ++cases;
    }
    if (cases == 0) SKIP("no vmodel fixtures in " << dir.string());
}

TEST_CASE("vmodel executable vs unified model, random rotated 3D models", "[variogram][parity][vmodel]") {
    std::string exe = GW_VMODEL_EXE_DEFAULT;
    if (const char* env = std::getenv("GW_VMODEL_EXE"); env && *env) exe = env;
    if (exe.empty() || !fs::exists(exe)) SKIP("vmodel executable not available (set GW_VMODEL_EXE)");

    gw::test::Rng rng(41);
    const auto work = fs::temp_directory_path() / ("gw_vmodel_" + std::to_string(rng.integer(0, 1 << 30)));
    fs::create_directories(work);
    const auto old_cwd = fs::current_path();
    fs::current_path(work);
    int total = 0;
    for (int k = 0; k < 40; ++k) {
        VmodelCase c;
        c.nlag = 12;
        const int ndir = rng.integer(2, 6);
        for (int i = 0; i < ndir; ++i)
            c.dirs.push_back({rng.uniform(0, 360), rng.coin(0.2) ? 0.0 : rng.uniform(-80, 80), rng.uniform(1, 15)});
        c.model.c0 = rng.coin(0.3) ? 0.0 : rng.uniform(0, 0.5);
        const int nst = rng.integer(1, 4);
        bool has_power = false;
        for (int i = 0; i < nst; ++i) {
            GslibStructure s;
            s.it = rng.integer(1, 5);
            if (s.it == 4 && has_power) s.it = 1;
            has_power = has_power || s.it == 4;
            s.cc = rng.uniform(0.05, 2.0);
            s.aa_hmax = s.it == 4 ? rng.uniform(0.3, 1.8) : rng.uniform(10, 120);
            s.aa_hmin = s.aa_hmax * rng.uniform(0.2, 1.0);
            s.aa_vert = s.aa_hmax * rng.uniform(0.1, 1.0);
            s.ang1 = rng.uniform(0, 360);
            s.ang2 = rng.coin(0.3) ? 0.0 : rng.uniform(-60, 60);
            s.ang3 = rng.coin(0.3) ? 0.0 : rng.uniform(-90, 90);
            c.model.structures.push_back(s);
        }
        {
            std::ofstream p("vmodel.par");
            p << "                  Parameters for VMODEL\n                  *********************\n\n"
              << "START OF PARAMETERS:\nvmodel.var\n"
              << ndir << " " << c.nlag << "\n";
            for (const auto& d : c.dirs) p << d.azm << " " << d.dip << " " << d.lag << "\n";
            for (const auto& l : par::write_lines(c.model, par::Shape::Gslib3d2Line)) p << l << "\n";
            std::ofstream("in.txt") << "vmodel.par\n";
        }
        fs::remove("vmodel.var");
#ifdef _WIN32
        const std::string cmd = "\"\"" + exe + "\" < in.txt > vmodel.log 2>&1\"";
#else
        const std::string cmd = "\"" + exe + "\" < in.txt > vmodel.log 2>&1";
#endif
        const int rc = std::system(cmd.c_str());
        INFO("model " << k);
        REQUIRE(rc == 0);
        // Re-read what was written, so parity covers the .par writer too.
        VmodelCase written;
        REQUIRE(parse_par(read_text("vmodel.par"), written));
        const auto rows = parse_var(read_text("vmodel.var"));
        REQUIRE(rows.size() == c.dirs.size() * static_cast<std::size_t>(c.nlag + 2));
        total += compare(written, rows, "random model " + std::to_string(k));
    }
    fs::current_path(old_cwd);
    std::error_code ec;
    fs::remove_all(work, ec);
    CHECK(total > 0);
}
