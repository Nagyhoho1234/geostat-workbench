// Native simulation (native.sgsim / native.sisim / postsim, WS11) against the
// GSLIB oracle fixtures (tests/oracle/v1), FUSION_PLAN §5.2:
//   * postsim x4: value by value at the GSLIB class (relative 1e-4 or half a
//     unit of the last printed digit);
//   * sgsim 3D (100 realizations, summary statistics) and 2D (10
//     realizations): ensemble mean, variance and quantiles within bounds
//     derived from the realization-to-realization spread of the GSLIB
//     ensemble and the two ensemble sizes; histogram reproduction (K–S
//     distance to the transform table's cdf); data reproduction at the
//     conditioning nodes;
//   * sisim (full IK, median IK): proportions below the thresholds against
//     the GSLIB realizations and the global cdf;
//   * exact small case: SGSIM with a full neighbourhood against the exact
//     (dense) simple-kriging conditional distribution, which also checks the
//     lusim fixture's realizations;
//   * variogram reproduction of an unconditional ensemble (P5–P95 band).
// Random numbers are not GSLIB's, so no realization is compared value by value.
#include "gw/estim/sim.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/convention/par_variogram.hpp"
#include "gw/model/geoeas.hpp"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

using namespace gw;
using namespace gw::engines;
namespace fs = std::filesystem;

namespace {

const fs::path kOracle = GW_ORACLE_V1_DIR;
const fs::path kRoot = GW_REPO_ROOT;

// ---- .par parsing ------------------------------------------------------------------------------
std::vector<std::string> par_lines(const fs::path& p) {
    std::ifstream in(p);
    std::vector<std::string> lines;
    std::string l;
    bool started = false;
    while (std::getline(in, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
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

// Dataset with X/Y(/Z), the variable and (optionally) a weight set "w".
Dataset load(const fs::path& file, int ix, int iy, int iz, int ivr, int iwt, std::string& variable) {
    auto t = geoeas::read(file);
    REQUIRE(t);
    geoeas::PointSpec spec;
    spec.x = static_cast<std::size_t>(ix - 1);
    spec.y = static_cast<std::size_t>(iy - 1);
    if (iz > 0) spec.z = static_cast<std::size_t>(iz - 1);
    spec.variables = {static_cast<std::size_t>(ivr - 1)};
    variable = t->names[static_cast<std::size_t>(ivr - 1)];
    auto d = geoeas::to_dataset(*t, spec);
    REQUIRE(d);
    if (iwt > 0) {
        WeightSet ws;
        ws.name = "w";
        ws.w = t->columns[static_cast<std::size_t>(iwt - 1)];
        d->weights.push_back(ws);
    }
    return *d;
}

VariogramModel model_at(const std::vector<std::string>& lines, std::size_t pos, bool is2d) {
    auto gm = convention::par::read_lines(lines, pos, convention::par::Shape::Gslib3d2Line);
    REQUIRE(gm);
    auto um = convention::from_gslib(*gm, is2d);
    REQUIRE(um);
    return um->value;
}

GridDef grid_at(const std::vector<std::string>& L, std::size_t i) {
    const auto gx = nums(L[i]), gy = nums(L[i + 1]), gz = nums(L[i + 2]);
    GridDef d;
    d.nx = std::int64_t(gx[0]);
    d.xmn = gx[1];
    d.xsiz = gx[2];
    d.ny = std::int64_t(gy[0]);
    d.ymn = gy[1];
    d.ysiz = gy[2];
    d.nz = std::int64_t(gz[0]);
    d.zmn = gz[1];
    d.zsiz = gz[2];
    return d;
}

fs::path scratch(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / "gw_parity_sim";
    fs::create_directories(dir);
    return dir / (name + ".gwgrid");
}

// ---- statistics ---------------------------------------------------------------------------------
struct Stats {
    double n = 0, mean = 0, var = 0;
    double q[5] = {0, 0, 0, 0, 0};   // p05 p25 p50 p75 p95 (nearest rank, as the summaries)
};
constexpr double kQp[5] = {0.05, 0.25, 0.50, 0.75, 0.95};
const char* const kQn[5] = {"p05", "p25", "p50", "p75", "p95"};

Stats stats_of(std::vector<double> v) {
    Stats s;
    s.n = double(v.size());
    if (v.empty()) return s;
    double m = 0.0;
    for (double x : v) m += x;
    m /= s.n;
    double q = 0.0;
    for (double x : v) q += (x - m) * (x - m);
    s.mean = m;
    s.var = q / s.n;
    std::sort(v.begin(), v.end());
    for (int k = 0; k < 5; ++k) {
        const std::size_t r = std::size_t(std::ceil(kQp[k] * s.n));
        s.q[k] = v[std::clamp<std::size_t>(r, 1, v.size()) - 1];
    }
    return s;
}

double sd_of(const std::vector<double>& v) {
    const double n = double(v.size());
    const double m = std::accumulate(v.begin(), v.end(), 0.0) / n;
    double q = 0.0;
    for (double x : v) q += (x - m) * (x - m);
    return std::sqrt(q / (n - 1.0));
}

std::vector<double> read_stack(const GridStack& st, std::int64_t r) {
    auto v = st.read(r);
    REQUIRE(v);
    return std::vector<double>(v->begin(), v->end());
}

// ---- postsim parity -------------------------------------------------------------------------------
std::vector<std::vector<double>> read_columns(const fs::path& p, std::vector<std::string>* names = nullptr) {
    auto t = geoeas::read(p);
    REQUIRE(t);
    if (names) *names = t->names;
    return t->columns;
}

}  // namespace

TEST_CASE("postsim parity with the GSLIB fixtures (E-type, probability, quantile, interval)", "[parity][sim][postsim]") {
    const GridDef def{25, 25, 1, 1.0, 1.0, 0.5, 2.0, 2.0, 1.0};
    auto stack = geoeas::read_realizations(kOracle / "sgsim_2d_10real/sgsim.out", def, 10, 0, scratch("postsim_in"));
    REQUIRE(stack);
    struct C {
        const char* id;
        estim::PostsimParams::Output out;
        std::vector<std::string> bands;   // in the fixture's column order
    };
    using O = estim::PostsimParams::Output;
    const C cases[] = {
        {"postsim_etype", O::EtypeVariance, {"etype", "variance"}},
        {"postsim_prob", O::Probability, {"prob_above", "mean_above", "mean_below", "variance"}},
        {"postsim_quantile", O::Quantile, {"quantile", "variance"}},
        {"postsim_interval", O::Interval, {"lower", "upper", "variance"}},
    };
    // GSLIB postsim accumulates in single precision: its variance carries a
    // cancellation error of a few float32 epsilons times the squared mean.
    JobContext ectx;
    auto et = estim::postsim(*stack, estim::PostsimParams{}, ectx);
    REQUIRE(et);
    const auto& etype = *et->band("etype");
    for (const auto& c : cases) {
        INFO(c.id);
        const auto L = par_lines(kOracle / c.id / "postsim.par");
        const auto o = nums(L[5]);
        estim::PostsimParams pp;
        pp.output = c.out;
        pp.param = o[1];
        JobContext ctx;
        auto g = estim::postsim(*stack, pp, ctx);
        REQUIRE(g);
        REQUIRE(g->band_names == c.bands);
        // The fixture's raw text (geoeas::read maps nothing to NaN by default).
        const auto cols = read_columns(kOracle / c.id / "postsim.out");
        REQUIRE(cols.size() == c.bands.size());
        std::size_t compared = 0;
        double worst = 0.0;
        for (std::size_t b = 0; b < cols.size(); ++b) {
            const auto* band = g->band(c.bands[b]);
            REQUIRE(band);
            REQUIRE(cols[b].size() == band->size());
            for (std::size_t i = 0; i < band->size(); ++i) {
                const double ref = cols[b][i], got = (*band)[i];
                if (ref == -999.0) {   // GSLIB's "no value" (empty conditional set)
                    CHECK(std::isnan(got));
                    continue;
                }
                // GSLIB class: relative 1e-4, or half a unit of the 4th decimal
                // printed by postsim; variances are float32 sums (|ref| < 1e-6 noise).
                double tol = std::max({1e-4 * std::abs(ref), 0.5e-4 + 1e-7, 2e-6});
                if (c.bands[b] == "variance") tol = std::max(tol, 8.0 * 1.1920929e-7 * etype[i] * etype[i]);
                const double err = std::abs(got - ref);
                worst = std::max(worst, err / tol);
                if (err > tol) {
                    INFO("band " << c.bands[b] << " node " << i << " ref " << ref << " got " << got);
                    CHECK(err <= tol);
                }
                ++compared;
            }
        }
        std::printf("[postsim] %s: %zu values, worst error / tolerance = %.3f\n", c.id, compared, worst);
        CHECK(compared > 0);
    }
}

namespace {

struct SgsimCase {
    Dataset data;
    VariogramModel model;
    SimParams sp;
    GridDef def;
    TransformTable table;
    estim::SgsimOptions opt;
    int nodmax = 0;
};

// sgsim.par → native inputs. The fixture's .trn file is the session's
// TransformTable (link 3) when present; the tails come from the .par file.
SgsimCase sgsim_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "sgsim.par");
    REQUIRE(L.size() >= 30);
    SgsimCase c;
    const auto cols = nums(L[1]);
    c.data = load(data_file(first_token(L[0])), int(cols[0]), int(cols[1]), int(cols[2]), int(cols[3]), int(cols[4]),
                  c.sp.kriging.variable);
    const auto trim = nums(L[2]);
    c.sp.kriging.tmin = trim[0];
    c.sp.kriging.tmax = trim[1];
    // Transform table (sgsim.trn written by GSLIB from the data).
    const auto zr = nums(L[8]), lt = nums(L[9]), ut = nums(L[10]);
    {
        std::ifstream in(kOracle / id / "sgsim.trn");
        double z, y;
        while (in >> z >> y) c.table.table.emplace_back(z, y);
        REQUIRE(!c.table.table.empty());
        c.table.source_variable = c.sp.kriging.variable;
        c.table.zmin = zr[0];
        c.table.zmax = zr[1];
        c.table.lower = {int(lt[0]), lt[1]};
        c.table.upper = {int(ut[0]), ut[1]};
    }
    c.sp.realizations = std::int64_t(nums(L[14])[0]);
    c.def = grid_at(L, 15);
    c.sp.seed = std::int64_t(nums(L[18])[0]);
    const auto nd = nums(L[19]);
    c.sp.kriging.search.min_data = int(nd[0]);
    c.sp.kriging.search.max_data = int(nd[1]);
    c.nodmax = int(nums(L[20])[0]);
    c.opt.max_previous_nodes = c.nodmax;
    c.sp.assign_data_to_nodes = int(nums(L[21])[0]) == 1;
    const auto mg = nums(L[22]);
    c.sp.multiple_grid_levels = int(mg[0]) == 1 ? int(mg[1]) : 0;
    c.sp.kriging.search.max_per_octant = int(nums(L[23])[0]);
    const auto rad = nums(L[24]), ang = nums(L[25]);
    c.sp.kriging.search.radii = {rad[0], rad[1], rad[2]};
    c.sp.kriging.search.angles = {ang[0], ang[1], ang[2]};
    const auto kt = nums(L[26]);
    REQUIRE(int(kt[0]) == 0);
    c.sp.kriging.type = KrigeParams::Type::Simple;
    c.model = model_at(L, 29, c.def.is2d());
    c.sp.back_transform = true;
    c.sp.method = SimParams::Method::SequentialGaussian;
    return c;
}

// Per-realization statistics of a GSLIB ensemble.
struct Ensemble {
    std::vector<Stats> real;
    Stats all;
};

Ensemble from_summary(const fs::path& p) {
    std::ifstream in(p);
    const auto j = nlohmann::json::parse(in);
    const auto conv = [](const nlohmann::json& o) {
        Stats s;
        s.n = o["n"];
        s.mean = o["mean"];
        s.var = o["variance"];
        for (int k = 0; k < 5; ++k) s.q[k] = o[kQn[k]];
        return s;
    };
    Ensemble e;
    for (const auto& r : j["realizations"]) e.real.push_back(conv(r));
    e.all = conv(j["all"]);
    return e;
}

Ensemble from_values(const std::vector<std::vector<double>>& reals) {
    Ensemble e;
    std::vector<double> all;
    for (const auto& r : reals) {
        std::vector<double> v;
        for (double x : r)
            if (!std::isnan(x)) v.push_back(x);
        e.real.push_back(stats_of(v));
        all.insert(all.end(), v.begin(), v.end());
    }
    e.all = stats_of(all);
    return e;
}

// Ensemble statistics of 'nat' against 'ref' (GSLIB): each pooled statistic
// within 4.5 standard errors, the standard error coming from the spread of
// that statistic between GSLIB realizations and both ensemble sizes.
void compare_ensembles(const char* label, const Ensemble& nat, const Ensemble& ref) {
    const double nn = double(nat.real.size()), nr = double(ref.real.size());
    const auto check = [&](const char* what, double vn, double vr, std::vector<double> spread_src) {
        const double sd = spread_src.size() >= 2 ? sd_of(spread_src) : 0.0;
        const double tol = 4.5 * sd * std::sqrt(1.0 / nn + 1.0 / nr);
        std::printf("[%s] %-8s native %10.4f  gslib %10.4f  |diff| %8.4f  tol %8.4f  (%.2f se)\n", label, what, vn,
                    vr, std::abs(vn - vr), tol, tol > 0 ? 4.5 * std::abs(vn - vr) / tol : 0.0);
        INFO(label << " " << what << ": native " << vn << " gslib " << vr << " tol " << tol);
        CHECK(std::abs(vn - vr) <= tol);
    };
    const auto pick = [&](auto f) {
        std::vector<double> v;
        for (const auto& s : ref.real) v.push_back(f(s));
        return v;
    };
    // Spread source: GSLIB realizations (the native one when GSLIB has a single realization).
    const Ensemble& src = ref.real.size() >= 2 ? ref : nat;
    const auto pick_src = [&](auto f) {
        std::vector<double> v;
        for (const auto& s : src.real) v.push_back(f(s));
        return v;
    };
    (void)pick;
    const auto mean_of = [](const Ensemble& e, auto f) {
        double s = 0.0;
        for (const auto& r : e.real) s += f(r);
        return s / double(e.real.size());
    };
    check("mean", mean_of(nat, [](const Stats& s) { return s.mean; }), mean_of(ref, [](const Stats& s) { return s.mean; }),
          pick_src([](const Stats& s) { return s.mean; }));
    check("variance", mean_of(nat, [](const Stats& s) { return s.var; }),
          mean_of(ref, [](const Stats& s) { return s.var; }), pick_src([](const Stats& s) { return s.var; }));
    for (int k = 0; k < 5; ++k)
        check(kQn[k], mean_of(nat, [k](const Stats& s) { return s.q[k]; }),
              mean_of(ref, [k](const Stats& s) { return s.q[k]; }), pick_src([k](const Stats& s) { return s.q[k]; }));
}

// Weighted cdf of the table's z values (the target histogram).
double table_cdf(const TransformTable& t, double z) {
    // Each table entry carries the same probability (equal-weight .trn from
    // GSLIB nscore without weights; declustered tables are not checked here).
    const auto& tab = t.table;
    const auto it = std::upper_bound(tab.begin(), tab.end(), z, [](double v, const auto& e) { return v < e.first; });
    return double(it - tab.begin()) / double(tab.size());
}

}  // namespace

TEST_CASE("sgsim 3D ensemble matches the GSLIB sgsim summaries (100 realizations)", "[parity][sim][sgsim]") {
    auto c = sgsim_case("sgsim_3d_100real");
    REQUIRE(c.sp.realizations == 100);
    SimInputs in;
    in.data = &c.data;
    in.model = &c.model;
    in.transform = &c.table;
    JobContext ctx;
    std::vector<std::string> notes;
    auto st = estim::sgsim(in, c.sp, c.def, scratch("sgsim3d"), ctx, c.opt, &notes);
    REQUIRE(st);
    for (const auto& n : notes) std::printf("[sgsim3d] note: %s\n", n.c_str());
    std::vector<std::vector<double>> reals;
    for (std::int64_t r = 0; r < st->realizations(); ++r) reals.push_back(read_stack(*st, r));
    const Ensemble nat = from_values(reals);
    const Ensemble ref = from_summary(kOracle / "sgsim_3d_100real/summary.json");
    REQUIRE(ref.real.size() == 100);
    compare_ensembles("sgsim3d", nat, ref);

    {   // first realization against sgsim_3d_1real
        const Ensemble one = from_summary(kOracle / "sgsim_3d_1real/summary.json");
        REQUIRE(one.real.size() == 1);
        // One realization each: the spread of single realizations (from the 100-real summary).
        Ensemble n1;
        n1.real = {nat.real.front()};
        Ensemble r1;
        r1.real = {one.real.front()};
        for (const auto& [what, vn, vr, f] :
             {std::tuple{"mean", n1.real[0].mean, r1.real[0].mean, 0}, std::tuple{"variance", n1.real[0].var, r1.real[0].var, 1}}) {
            std::vector<double> spread;
            for (const auto& s : ref.real) spread.push_back(f == 0 ? s.mean : s.var);
            const double tol = 4.5 * sd_of(spread) * std::sqrt(2.0);
            INFO(what << " native " << vn << " gslib " << vr << " tol " << tol);
            CHECK(std::abs(vn - vr) <= tol);
        }
    }

    {   // histogram reproduction (K-S distance to the transform table)
        std::vector<double> all;
        for (const auto& r : reals) all.insert(all.end(), r.begin(), r.end());
        std::sort(all.begin(), all.end());
        double dn = 0.0;
        const double n = double(all.size());
        for (std::size_t i = 0; i < all.size(); ++i) {
            const double f = table_cdf(c.table, all[i]);
            dn = std::max({dn, std::abs(double(i + 1) / n - f), std::abs(double(i) / n - f)});
        }
        // GSLIB's distance at its printed quantiles (a lower bound of its K-S distance).
        double dg = 0.0;
        for (int k = 0; k < 5; ++k) dg = std::max(dg, std::abs(table_cdf(c.table, ref.all.q[k]) - kQp[k]));
        // Bound: the K-S distance of one realization fluctuates with the
        // realization mean; 4.5 x the relative spread of the GSLIB realization
        // means over sqrt(100) realizations, plus GSLIB's own distance.
        std::vector<double> means;
        for (const auto& s : ref.real) means.push_back(s.mean);
        const double tol = dg + 4.5 * 0.4 * sd_of(means) / std::sqrt(ref.all.var) / std::sqrt(100.0) + 0.02;
        std::printf("[sgsim3d] K-S native %.4f, GSLIB (at quantiles) %.4f, bound %.4f\n", dn, dg, tol);
        CHECK(dn <= tol);
    }

    {   // data reproduction at the conditioning nodes
        const auto* cx = c.data.column(c.data.columns[c.data.roles.at(ColumnRole::X).front()].name);
        const auto* cy = c.data.column(c.data.columns[c.data.roles.at(ColumnRole::Y).front()].name);
        const auto* cz = c.data.column(c.data.columns[c.data.roles.at(ColumnRole::Z).front()].name);
        const auto* cv = c.data.column(c.sp.kriging.variable);
        // Nodes holding exactly one datum within half a cell must equal it in every realization.
        std::vector<int> count(std::size_t(c.def.cell_count()), 0);
        std::vector<double> value(std::size_t(c.def.cell_count()), 0.0);
        for (std::size_t i = 0; i < cv->values.size(); ++i) {
            const auto ix = std::int64_t(std::floor((cx->values[i] - c.def.xmn) / c.def.xsiz + 0.5));
            const auto iy = std::int64_t(std::floor((cy->values[i] - c.def.ymn) / c.def.ysiz + 0.5));
            const auto iz = std::int64_t(std::floor((cz->values[i] - c.def.zmn) / c.def.zsiz + 0.5));
            if (ix < 0 || iy < 0 || iz < 0 || ix >= c.def.nx || iy >= c.def.ny || iz >= c.def.nz) continue;
            const auto k = std::size_t(c.def.index(ix, iy, iz));
            ++count[k];
            value[k] = cv->values[i];
        }
        // Nodes holding several data keep the closest one: the value must be one of them.
        std::vector<std::vector<double>> cell_values(count.size());
        for (std::size_t i = 0; i < cv->values.size(); ++i) {
            const auto ix = std::int64_t(std::floor((cx->values[i] - c.def.xmn) / c.def.xsiz + 0.5));
            const auto iy = std::int64_t(std::floor((cy->values[i] - c.def.ymn) / c.def.ysiz + 0.5));
            const auto iz = std::int64_t(std::floor((cz->values[i] - c.def.zmn) / c.def.zsiz + 0.5));
            if (ix < 0 || iy < 0 || iz < 0 || ix >= c.def.nx || iy >= c.def.ny || iz >= c.def.nz) continue;
            cell_values[std::size_t(c.def.index(ix, iy, iz))].push_back(cv->values[i]);
        }
        std::size_t checked = 0, single = 0;
        for (std::size_t k = 0; k < count.size(); ++k) {
            if (count[k] == 0) continue;
            const float first = static_cast<float>(reals.front()[k]);
            const bool is_datum = std::any_of(cell_values[k].begin(), cell_values[k].end(),
                                              [&](double v) { return float(v) == first; });
            CHECK(is_datum);
            if (count[k] == 1) {
                CHECK(first == float(value[k]));
                ++single;
            }
            for (const auto& r : reals) CHECK(static_cast<float>(r[k]) == first);
            ++checked;
        }
        std::printf("[sgsim3d] %zu nodes hold data (%zu a single datum)\n", checked, single);
        CHECK(checked > 50);
    }
}

TEST_CASE("sgsim 2D declustered ensemble matches the GSLIB realizations (sgsim_2d_10real)", "[parity][sim][sgsim]") {
    auto c = sgsim_case("sgsim_2d_10real");
    // The session table of a weighted nscore run is the .trn written by GSLIB.
    c.table.weight_set = "w";
    SimInputs in;
    in.data = &c.data;
    in.model = &c.model;
    in.transform = &c.table;
    c.sp.realizations = 60;
    JobContext ctx;
    auto st = estim::sgsim(in, c.sp, c.def, scratch("sgsim2d"), ctx, c.opt);
    REQUIRE(st);
    std::vector<std::vector<double>> reals;
    for (std::int64_t r = 0; r < st->realizations(); ++r) reals.push_back(read_stack(*st, r));
    const Ensemble nat = from_values(reals);
    // GSLIB: 10 realizations of 625 values.
    const auto cols = read_columns(kOracle / "sgsim_2d_10real/sgsim.out");
    REQUIRE(cols.size() == 1);
    REQUIRE(cols[0].size() == 6250);
    std::vector<std::vector<double>> gr(10);
    for (std::size_t r = 0; r < 10; ++r) gr[r].assign(cols[0].begin() + std::ptrdiff_t(r * 625), cols[0].begin() + std::ptrdiff_t((r + 1) * 625));
    const Ensemble ref = from_values(gr);
    compare_ensembles("sgsim2d", nat, ref);
}

namespace {

struct SisimCase {
    Dataset data;
    IndicatorModelSet ims;
    SimParams sp;
    GridDef def;
    estim::SisimOptions opt;
};

SisimCase sisim_case(const std::string& id) {
    const auto L = par_lines(kOracle / id / "sisim.par");
    REQUIRE(L.size() >= 40);
    SisimCase c;
    c.opt.categorical = int(nums(L[0])[0]) == 0;
    const auto ncut = std::size_t(nums(L[1])[0]);
    c.ims.cutoffs = nums(L[2]);
    c.opt.global = nums(L[3]);
    REQUIRE(c.ims.cutoffs.size() == ncut);
    const auto cols = nums(L[5]);
    c.data = load(data_file(first_token(L[4])), int(cols[0]), int(cols[1]), int(cols[2]), int(cols[3]), 0,
                  c.sp.kriging.variable);
    const auto trim = nums(L[10]);
    c.sp.kriging.tmin = trim[0];
    c.sp.kriging.tmax = trim[1];
    const auto zr = nums(L[11]), lt = nums(L[12]), mt = nums(L[13]), ut = nums(L[14]);
    c.opt.zmin = zr[0];
    c.opt.zmax = zr[1];
    c.opt.lower = {int(lt[0]), lt[1]};
    c.opt.middle = {int(mt[0]), mt[1]};
    c.opt.upper = {int(ut[0]), ut[1]};
    // Tabulated tails (option 3) use the conditioning data; the fixtures use cluster.dat with weights.
    c.sp.realizations = std::int64_t(nums(L[20])[0]);
    c.def = grid_at(L, 21);
    c.sp.seed = std::int64_t(nums(L[24])[0]);
    c.sp.kriging.search.min_data = 0;
    c.sp.kriging.search.max_data = int(nums(L[25])[0]);
    c.opt.max_previous_nodes = int(nums(L[26])[0]);
    c.sp.assign_data_to_nodes = int(nums(L[28])[0]) == 1;
    const auto mg = nums(L[29]);
    c.sp.multiple_grid_levels = int(mg[0]) == 1 ? int(mg[1]) : 0;
    c.sp.kriging.search.max_per_octant = int(nums(L[30])[0]);
    const auto rad = nums(L[31]), ang = nums(L[32]);
    c.sp.kriging.search.radii = {rad[0], rad[1], rad[2]};
    c.sp.kriging.search.angles = {ang[0], ang[1], ang[2]};
    const auto mik = nums(L[33]);
    c.ims.median_ik = int(mik[0]) == 1;
    c.sp.kriging.type = int(nums(L[34])[0]) == 0 ? KrigeParams::Type::Simple : KrigeParams::Type::Ordinary;
    std::size_t pos = 35;
    auto models = convention::par::read_indicator_lines(L, pos, ncut);
    REQUIRE(models);
    for (const auto& gm : *models) {
        auto um = convention::from_gslib(gm, c.def.is2d());
        REQUIRE(um);
        c.ims.models.push_back(um->value);
    }
    if (c.ims.median_ik) {
        // Median IK: the model of the cutoff closest to the median cutoff.
        const double med = mik[1];
        std::size_t best = 0;
        for (std::size_t k = 1; k < ncut; ++k)
            if (std::abs(c.ims.cutoffs[k] - med) < std::abs(c.ims.cutoffs[best] - med)) best = k;
        c.ims.models = {c.ims.models[best]};
    }
    c.sp.method = SimParams::Method::SequentialIndicator;
    return c;
}

std::vector<double> proportions_below(const std::vector<std::vector<double>>& reals, const std::vector<double>& cut,
                                      std::vector<std::vector<double>>* per_real = nullptr) {
    std::vector<double> p(cut.size(), 0.0);
    double n = 0.0;
    for (const auto& r : reals) {
        std::vector<double> pr(cut.size(), 0.0);
        for (double v : r)
            for (std::size_t k = 0; k < cut.size(); ++k)
                if (v <= cut[k]) pr[k] += 1.0;
        for (std::size_t k = 0; k < cut.size(); ++k) {
            p[k] += pr[k];
            pr[k] /= double(r.size());
        }
        n += double(r.size());
        if (per_real) per_real->push_back(pr);
    }
    for (auto& x : p) x /= n;
    return p;
}

}  // namespace

TEST_CASE("sisim ensembles reproduce the GSLIB sisim proportions (full and median IK)", "[parity][sim][sisim]") {
    // GSLIB median-IK realizations: 5 x 2500 values (the spread source).
    auto cm = sisim_case("sisim_median_5real");
    REQUIRE(cm.ims.median_ik);
    const auto gcol = read_columns(kOracle / "sisim_median_5real/sisim.out");
    REQUIRE(gcol[0].size() == 5 * 2500);
    std::vector<std::vector<double>> gmed(5);
    for (std::size_t r = 0; r < 5; ++r) gmed[r].assign(gcol[0].begin() + std::ptrdiff_t(r * 2500), gcol[0].begin() + std::ptrdiff_t((r + 1) * 2500));
    std::vector<std::vector<double>> gper;
    const auto pg_med = proportions_below(gmed, cm.ims.cutoffs, &gper);
    std::vector<double> sd(cm.ims.cutoffs.size());
    for (std::size_t k = 0; k < sd.size(); ++k) {
        std::vector<double> v;
        for (const auto& pr : gper) v.push_back(pr[k]);
        sd[k] = std::max(sd_of(v), 0.01);   // 5 realizations: floor the estimated spread
    }

    const auto run = [&](SisimCase& c, std::int64_t nreal, const char* name) {
        SimInputs in;
        in.data = &c.data;
        in.indicator_models = &c.ims;
        c.sp.realizations = nreal;
        JobContext ctx;
        std::vector<std::string> notes;
        auto st = estim::sisim(in, c.sp, c.def, scratch(name), ctx, c.opt, &notes);
        REQUIRE(st);
        std::vector<std::vector<double>> reals;
        for (std::int64_t r = 0; r < nreal; ++r) reals.push_back(read_stack(*st, r));
        return reals;
    };
    const std::int64_t nn = 40;
    {
        const auto nat = run(cm, nn, "sisim_med");
        const auto pn = proportions_below(nat, cm.ims.cutoffs);
        for (std::size_t k = 0; k < pn.size(); ++k) {
            const double tol = 4.5 * sd[k] * std::sqrt(1.0 / double(nn) + 1.0 / 5.0);
            std::printf("[sisim median] F(%5.2f): native %.4f gslib %.4f global %.4f tol %.4f\n", cm.ims.cutoffs[k], pn[k],
                        pg_med[k], cm.opt.global[k], tol);
            CHECK(std::abs(pn[k] - pg_med[k]) <= tol);
        }
        // Values inside [zmin, zmax].
        for (const auto& r : nat)
            for (double v : r) {
                REQUIRE(v >= *cm.opt.zmin);
                REQUIRE(v <= *cm.opt.zmax);
            }
    }
    {
        auto cf = sisim_case("sisim_full_sk");
        REQUIRE(!cf.ims.median_ik);
        const auto gf = read_columns(kOracle / "sisim_full_sk/sisim.out");
        REQUIRE(gf[0].size() == 2500);
        const auto pg = proportions_below({gf[0]}, cf.ims.cutoffs);
        const auto nat = run(cf, nn, "sisim_full");
        const auto pn = proportions_below(nat, cf.ims.cutoffs);
        for (std::size_t k = 0; k < pn.size(); ++k) {
            const double tol = 4.5 * sd[k] * std::sqrt(1.0 / double(nn) + 1.0);
            std::printf("[sisim full] F(%5.2f): native %.4f gslib %.4f global %.4f tol %.4f\n", cf.ims.cutoffs[k], pn[k],
                        pg[k], cf.opt.global[k], tol);
            CHECK(std::abs(pn[k] - pg[k]) <= tol);
        }
    }
}

namespace {

// Dense simple kriging (all data) for the exact conditional distribution.
// Solves A x = b by Cholesky (A symmetric positive definite).
struct Dense {
    std::size_t n;
    std::vector<double> l;   // lower triangle, row-major n x n
    explicit Dense(const std::vector<double>& a, std::size_t n_) : n(n_), l(a) {
        for (std::size_t j = 0; j < n; ++j) {
            double d = l[j * n + j];
            for (std::size_t k = 0; k < j; ++k) d -= l[j * n + k] * l[j * n + k];
            REQUIRE(d > 0.0);
            d = std::sqrt(d);
            l[j * n + j] = d;
            for (std::size_t i = j + 1; i < n; ++i) {
                double s = l[i * n + j];
                for (std::size_t k = 0; k < j; ++k) s -= l[i * n + k] * l[j * n + k];
                l[i * n + j] = s / d;
            }
        }
    }
    std::vector<double> solve(std::vector<double> b) const {
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t k = 0; k < i; ++k) b[i] -= l[i * n + k] * b[k];
            b[i] /= l[i * n + i];
        }
        for (std::size_t i = n; i-- > 0;) {
            for (std::size_t k = i + 1; k < n; ++k) b[i] -= l[k * n + i] * b[k];
            b[i] /= l[i * n + i];
        }
        return b;
    }
};

struct Exact {
    std::vector<double> mean, var;
};

Exact exact_sk(const VariogramModel& m, const std::vector<double>& x, const std::vector<double>& y,
               const std::vector<double>& v, const GridDef& def) {
    const double c0 = m.total_sill();
    const auto cov = [&](double dx, double dy) { return c0 - m.gamma(dx, dy, 0.0); };
    const std::size_t n = x.size();
    std::vector<double> a(n * n);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) a[i * n + j] = cov(x[i] - x[j], y[i] - y[j]);
    const Dense d(a, n);
    Exact e;
    for (std::int64_t iy = 0; iy < def.ny; ++iy)
        for (std::int64_t ix = 0; ix < def.nx; ++ix) {
            const double x0 = def.xmn + double(ix) * def.xsiz, y0 = def.ymn + double(iy) * def.ysiz;
            std::vector<double> b(n);
            for (std::size_t i = 0; i < n; ++i) b[i] = cov(x[i] - x0, y[i] - y0);
            const auto w = d.solve(b);
            double mu = 0.0, s2 = c0;
            for (std::size_t i = 0; i < n; ++i) {
                mu += w[i] * v[i];
                s2 -= w[i] * b[i];
            }
            e.mean.push_back(mu);
            e.var.push_back(std::max(s2, 0.0));
        }
    return e;
}

}  // namespace

TEST_CASE("exact small case: lusim fixture and native sgsim against the dense conditional distribution",
          "[parity][sim][lusim]") {
    const auto L = par_lines(kOracle / "lusim_2d/lusim.par");
    const auto cols = nums(L[1]);
    std::string var;
    const Dataset data = load(kOracle / "nscore_cluster_wt" / first_token(L[0]), int(cols[0]), int(cols[1]),
                              int(cols[2]), int(cols[3]), 0, var);
    const GridDef def = grid_at(L, 7);
    const std::int64_t nreal = std::int64_t(nums(L[6])[0]);
    const VariogramModel model = model_at(L, 11, true);
    const auto& X = data.columns[data.roles.at(ColumnRole::X).front()].values;
    const auto& Y = data.columns[data.roles.at(ColumnRole::Y).front()].values;
    const auto& V = data.column(var)->values;

    SECTION("lusim realizations are draws from the exact conditional distribution") {
        const Exact ex = exact_sk(model, X, Y, V, def);
        const auto lu = read_columns(kOracle / "lusim_2d/lusim.out");
        REQUIRE(lu[0].size() == std::size_t(nreal * def.cell_count()));
        // Standardised residuals over 5 x 100 nodes: mean 0, variance 1.
        double s = 0.0, q = 0.0, n = 0.0;
        for (std::int64_t r = 0; r < nreal; ++r)
            for (std::size_t i = 0; i < ex.mean.size(); ++i) {
                const double val = lu[0][std::size_t(r) * ex.mean.size() + i];
                if (ex.var[i] < 1e-9) {   // node on a datum: reproduced (4 printed decimals)
                    CHECK(std::abs(val - ex.mean[i]) <= 1e-4);
                    continue;
                }
                const double z = (val - ex.mean[i]) / std::sqrt(ex.var[i]);
                s += z;
                q += z * z;
                n += 1.0;
            }
        const double m = s / n, v = q / n - m * m;
        // Residuals of one realization are spatially correlated: allow 3x the iid standard errors.
        std::printf("[lusim] standardised residuals: mean %.4f var %.4f (n = %.0f)\n", m, v, n);
        CHECK(std::abs(m) <= 3.0 * 4.0 / std::sqrt(n) * std::sqrt(100.0 / 5.0) / 2.0);
        CHECK(std::abs(v - 1.0) <= 0.35);
    }

    SECTION("native sgsim with a full neighbourhood reproduces the exact conditional mean and variance") {
        // 20 conditioning data (every 7th) so that full neighbourhoods stay small.
        Dataset sub;
        sub.columns = {Column{"x", {}}, Column{"y", {}}, Column{"ns", {}}};
        sub.roles[ColumnRole::X] = {0};
        sub.roles[ColumnRole::Y] = {1};
        sub.roles[ColumnRole::Variable] = {2};
        for (std::size_t i = 0; i < V.size(); i += 7) {
            sub.columns[0].values.push_back(X[i]);
            sub.columns[1].values.push_back(Y[i]);
            sub.columns[2].values.push_back(V[i]);
        }
        const Exact ex = exact_sk(model, sub.columns[0].values, sub.columns[1].values, sub.columns[2].values, def);
        SimParams sp;
        sp.kriging.variable = "ns";
        sp.kriging.type = KrigeParams::Type::Simple;
        sp.kriging.search.max_data = 64;
        sp.kriging.search.min_data = 0;
        sp.assign_data_to_nodes = false;   // data off-grid: exact SK at the nodes
        sp.back_transform = false;         // the data are normal scores already
        sp.realizations = 400;
        sp.seed = 1234567;
        estim::SgsimOptions opt;
        opt.max_previous_nodes = 128;      // every previously simulated node
        SimInputs in;
        in.data = &sub;
        in.model = &model;
        JobContext ctx;
        auto st = estim::sgsim(in, sp, def, scratch("exact"), ctx, opt);
        REQUIRE(st);
        const std::size_t nodes = std::size_t(def.cell_count());
        std::vector<double> s(nodes, 0.0), q(nodes, 0.0);
        for (std::int64_t r = 0; r < sp.realizations; ++r) {
            const auto v = read_stack(*st, r);
            for (std::size_t i = 0; i < nodes; ++i) {
                s[i] += v[i];
                q[i] += v[i] * v[i];
            }
        }
        const double n = double(sp.realizations);
        double worst_m = 0.0, worst_v = 0.0;
        for (std::size_t i = 0; i < nodes; ++i) {
            const double m = s[i] / n, v = q[i] / n - m * m;
            if (ex.var[i] < 1e-9) {   // node on a datum: reproduced in every realization
                CHECK(std::abs(m - ex.mean[i]) <= 1e-5);
                CHECK(v <= 1e-8);
                continue;
            }
            const double se_m = std::sqrt(ex.var[i] / n);
            const double se_v = ex.var[i] * std::sqrt(2.0 / (n - 1.0));
            worst_m = std::max(worst_m, std::abs(m - ex.mean[i]) / se_m);
            worst_v = std::max(worst_v, std::abs(v - ex.var[i]) / se_v);
            CHECK(std::abs(m - ex.mean[i]) <= 4.5 * se_m + 1e-9);
            CHECK(std::abs(v - ex.var[i]) <= 4.5 * se_v + 1e-9);
        }
        std::printf("[exact] 100 nodes x 400 realizations: worst |E-type - SK| = %.2f se, worst |var - SK var| = %.2f se\n",
                    worst_m, worst_v);
    }
}

TEST_CASE("unconditional sgsim reproduces the variogram model (P5-P95 band)", "[parity][sim][variogram]") {
    // Normal-score space, isotropic spherical model with a nugget.
    VariogramModel m;
    m.nugget_micro = 0.1;
    Structure st;
    st.type = StructureType::Spherical;
    st.sill = 0.9;
    st.length = 16.0;
    m.structures = {st};
    Dataset empty;
    empty.columns = {Column{"x", {}}, Column{"y", {}}, Column{"v", {}}};
    empty.roles[ColumnRole::X] = {0};
    empty.roles[ColumnRole::Y] = {1};
    SimParams sp;
    sp.kriging.variable = "v";
    sp.kriging.type = KrigeParams::Type::Simple;
    sp.kriging.search.radii = {40.0, 40.0, 40.0};
    sp.kriging.search.max_data = 24;
    sp.back_transform = false;
    sp.multiple_grid_levels = 3;
    sp.realizations = 60;
    sp.seed = 777;
    const GridDef def{64, 64, 1, 0.5, 0.5, 0.5, 1.0, 1.0, 1.0};
    SimInputs in;
    in.data = &empty;
    in.model = &m;
    JobContext ctx;
    auto stack = estim::sgsim(in, sp, def, scratch("vario"), ctx);
    REQUIRE(stack);
    const int nlag = 24;
    std::vector<std::vector<double>> g(std::size_t(sp.realizations), std::vector<double>(nlag + 1, 0.0));
    for (std::int64_t r = 0; r < sp.realizations; ++r) {
        const auto v = read_stack(*stack, r);
        for (int h = 1; h <= nlag; ++h) {
            double s = 0.0, n = 0.0;
            for (std::int64_t y = 0; y < def.ny; ++y)
                for (std::int64_t x = 0; x + h < def.nx; ++x) {
                    const double d = v[std::size_t(def.index(x + h, y))] - v[std::size_t(def.index(x, y))];
                    s += d * d;
                    n += 1.0;
                }
            for (std::int64_t y = 0; y + h < def.ny; ++y)
                for (std::int64_t x = 0; x < def.nx; ++x) {
                    const double d = v[std::size_t(def.index(x, y + h))] - v[std::size_t(def.index(x, y))];
                    s += d * d;
                    n += 1.0;
                }
            g[std::size_t(r)][std::size_t(h)] = 0.5 * s / n;
        }
    }
    int outside = 0;
    for (int h = 1; h <= nlag; ++h) {
        std::vector<double> v;
        for (const auto& gr : g) v.push_back(gr[std::size_t(h)]);
        std::sort(v.begin(), v.end());
        const double p05 = v[std::size_t(0.05 * double(v.size()))], p95 = v[std::size_t(0.95 * double(v.size())) - 1];
        const double mean = std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
        const double model = m.gamma(double(h), 0.0, 0.0);
        const double sd = sd_of(v);
        std::printf("[vario] h=%2d model %.3f mean %.3f P5 %.3f P95 %.3f\n", h, model, mean, p05, p95);
        if (model < p05 || model > p95) ++outside;
        // Mean reproduction: within 4.5 standard errors plus 5 % of the sill
        // (the limited neighbourhood of SGSIM biases long lags slightly).
        CHECK(std::abs(mean - model) <= 4.5 * sd / std::sqrt(double(v.size())) + 0.05);
    }
    CHECK(outside == 0);
}
