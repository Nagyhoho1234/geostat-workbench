// Surfer parity of the Gridding Studio interpolators copied into the Workbench
// (E-V-7 / E11, docs/validation/findings.md V-F3, V-F4, V-F5, V-F9; decision D48).
//
// Fixtures: tests/parity/surfer/data_methods/*.json, written by
// tools/validation/export_method_fixtures.py from stored Surfer 30.01.218 grids
// (C:\gridding\surfer-compare harness; cases in tools/validation/surfer_cases).
// Surfer is not needed at test time.
#include "surfer_case.hpp"

#include "gs_interpolators.hpp"

#include "gw/engines/services.hpp"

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

const fs::path kFixtures = GW_SURFER_METHOD_FIXTURES_DIR;

json load(const std::string& name) {
    std::ifstream in(kFixtures / (name + ".json"));
    INFO(name);
    REQUIRE(in);
    return json::parse(in);
}

std::vector<double> arr(const json& a) {
    std::vector<double> v;
    for (const auto& x : a) v.push_back(x.is_null() ? std::numeric_limits<double>::quiet_NaN() : x.get<double>());
    return v;
}

struct Diff {
    double max_abs = 0.0;
    int surfer_blank_only = 0;   // Surfer blank, Workbench value
    int ours_blank_only = 0;     // Workbench blank, Surfer value
    std::size_t compared = 0;
    std::size_t within = 0;      // |diff| <= tol
};

Diff diff(const std::vector<double>& ours, const std::vector<double>& surfer, double tol) {
    Diff d;
    REQUIRE(ours.size() == surfer.size());
    for (std::size_t i = 0; i < ours.size(); ++i) {
        const bool fo = std::isfinite(ours[i]), fs_ = std::isfinite(surfer[i]);
        if (fo && !fs_) ++d.surfer_blank_only;
        if (!fo && fs_) ++d.ours_blank_only;
        if (!fo || !fs_) continue;
        const double e = std::abs(ours[i] - surfer[i]);
        d.max_abs = std::max(d.max_abs, e);
        d.within += e <= tol ? 1u : 0u;
        ++d.compared;
    }
    return d;
}

Dataset dataset_of(const json& fx) {
    Dataset d;
    d.name = "case";
    Column x{"X", {}}, y{"Y", {}}, z{"Z", {}};
    for (const auto& p : fx.at("points")) {
        x.values.push_back(p.at(0).get<double>());
        y.values.push_back(p.at(1).get<double>());
        z.values.push_back(p.at(2).get<double>());
    }
    d.columns = {x, y, z};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

GridDef grid_of(const json& fx) {
    const auto& g = fx.at("grid");
    GridDef def;
    def.nx = g.at("cols").get<int>();
    def.ny = g.at("rows").get<int>();
    def.nz = 1;
    def.xmn = g.at("xmin").get<double>();
    def.ymn = g.at("ymin").get<double>();
    def.zmn = 0.0;
    def.xsiz = (g.at("xmax").get<double>() - def.xmn) / double(def.nx - 1);
    def.ysiz = (g.at("ymax").get<double>() - def.ymn) / double(def.ny - 1);
    def.zsiz = 1.0;
    return def;
}

engines::ServiceRegistry& registry() {
    static engines::ServiceRegistry r;
    static const bool once = [] {
        engines::register_engine_services(r);
        return true;
    }();
    (void)once;
    return r;
}

// Surfer case params -> gs.* interpolator options.
json options_of(const json& fx, bool surfer_compatible) {
    const auto& p = fx.at("params");
    const std::string m = fx.at("method").get<std::string>();
    json o = json::object();
    if (m == "rbf") {
        const std::string k = p.value("kernel", "mq");
        o["kernel"] = k == "imq" ? "inverse_multiquadric" : k == "multilog" ? "multilog"
                      : k == "natcubic" ? "natural_cubic" : k == "tps" ? "thin_plate_spline" : "multiquadric";
        o["r_squared"] = p.value("r2", 0.0);
        if (p.contains("aniso_ratio")) {
            // Surfer: ratio and angle counter-clockwise from +X -> azimuth 90 - angle
            o["anisotropy_ratio"] = p.at("aniso_ratio").get<double>();
            o["anisotropy_azimuth"] = 90.0 - p.value("aniso_angle", 0.0);
        }
        o["surfer_compatible"] = surfer_compatible;
    } else if (m == "natural_neighbor") {
        o["surfer_compatible"] = surfer_compatible;
    } else if (m == "min_curvature") {
        o["internal_tension"] = p.value("internal_tension", 0.0);
        o["boundary_tension"] = p.value("boundary_tension", 0.0);
        o["relaxation"] = 1.6;            // converged runs: the SOR factor does not change the solution
        o["tolerance"] = 1e-6;
        o["max_iterations"] = 20000;
        o["use_outside_data"] = surfer_compatible;
    }
    return o;
}

std::string service_of(const json& fx) {
    const std::string m = fx.at("method").get<std::string>();
    if (m == "rbf") return std::string(engines::ids::kGsRbf);
    if (m == "min_curvature") return std::string(engines::ids::kGsMinCurvature);
    if (m == "natural_neighbor") return std::string(engines::ids::kGsNaturalNeighbour);
    FAIL("no service for " << m);
    return {};
}

std::vector<double> run(const json& fx, bool surfer_compatible, std::vector<std::string>* notes = nullptr) {
    auto svc = registry().create<engines::IInterpolator>(service_of(fx));
    REQUIRE(svc);
    engines::InterpParams ip;
    ip.variable = "Z";
    ip.options = options_of(fx, surfer_compatible);
    JobContext ctx;
    auto g = svc->run(dataset_of(fx), ip, grid_of(fx), ctx);
    INFO(fx.at("name").get<std::string>() << ": " << (g ? std::string() : g.error().message));
    REQUIRE(g);
    if (notes) *notes = svc->run_notes();
    return *g->band("estimate");
}

double tight(const json& fx) { return 1e-6 * fx.at("z_range").get<double>(); }

// gs.min_curvature's config (same option mapping as the service), solved
// single-threaded: the colour-parallel sweeps of tiny grids are slow under load.
std::vector<double> run_mc(const json& fx, bool use_outside_data, bool surfer_formulation = false) {
    auto svc = registry().create<engines::IInterpolator>(engines::ids::kGsMinCurvature);
    REQUIRE(svc);
    json o = options_of(fx, use_outside_data);
    o["surfer_compatible"] = surfer_formulation;
    auto opts = engines::resolve_interpolation_options(svc->parameters(), o);
    REQUIRE(opts);
    const GridDef def = grid_of(fx);
    auto geom = def.to_gs2d();
    REQUIRE(geom);
    auto cfg = engines::gsadapt::min_curvature_config(*opts, *geom);
    cfg.threads = 1;
    if (surfer_formulation) {
        // converge far below Surfer's MaxResidual: the comparison is then with
        // Surfer's converged surface (lattice12 needs ~40000 sweeps at 1e-9)
        cfg.tolerance = 1e-9;
        cfg.max_iterations = 200000;
    }
    std::vector<gs::gridding::PipelinePoint> pts;
    for (const auto& p : fx.at("points"))
        pts.push_back({p.at(0).get<double>(), p.at(1).get<double>(), p.at(2).get<double>()});
    JobContext ctx;
    auto r = gs::gridding::grid_minimum_curvature(pts, cfg, ctx);
    REQUIRE(r);
    return r->grid.z;   // row 0 = ymin, x fastest (the Workbench order)
}

}  // namespace

// RBF (V-F4): Surfer's interpolant has a polynomial term (constant for the
// multiquadric / inverse multiquadric, linear for multilog, natural cubic and
// thin plate) and its automatic R^2 is the data-extent formula rounded to two
// significant digits. surfer_compatible reproduces Surfer's grids for every
// kernel, with anisotropy and with the automatic R^2; Gridding Studio's
// default interpolant stays different.
TEST_CASE("Surfer parity: gs.rbf surfer_compatible reproduces Surfer (V-F4)", "[parity][surfer][methods]") {
    for (const char* name : {"smoke_rbf_mq", "gsd_rbf_imq_diablo11", "gsd_rbf_multilog_diablo11",
                             "gsd_rbf_natcubic_diablo11", "gsd_rbf_tps_diablo11", "gsd_rbf_mq_aniso_diablo11",
                             "gsd_rbf_mq_default_diablo11", "gsd_rbf_mq_default_aniso_diablo11",
                             "gsd_rbf_mq_default_lat12", "gsd_rbf_mq_default_lat12_wide"}) {
        const json fx = load(name);
        const auto S = arr(fx.at("surfer").at("estimate"));
        std::vector<std::string> notes;
        const Diff on = diff(run(fx, true, &notes), S, tight(fx));
        INFO(name << ": surfer_compatible max |diff| " << on.max_abs);
        CHECK(on.surfer_blank_only == 0);
        CHECK(on.ours_blank_only == 0);
        CHECK(on.within == S.size());
        const Diff off = diff(run(fx, false), S, tight(fx));
        INFO(name << ": Gridding Studio max |diff| " << off.max_abs);
        CHECK(off.max_abs > 1e-3 * fx.at("z_range").get<double>());
        if (fx.at("params").value("r2", 0.0) == 0.0) {
            bool r2_note = false;
            for (const auto& n : notes) r2_note = r2_note || n.find("two significant digits") != std::string::npos;
            CHECK(r2_note);
        }
    }
}

// Natural neighbour (V-F9, hull edges): Surfer blanks nodes closer than 0.4 x
// min(dx, dy) to the convex hull (boundary included); surfer_compatible
// reproduces Surfer's blank mask exactly. Gridding Studio interpolates every
// node inside the hull. Values: the copied code clipped the new Voronoi cell of
// a node to a fixed box, which truncated it next to long hull edges; with the
// fix (Gridding Studio 8f44ab1, default) every diablo node matches Surfer to the
// tight tolerance. On the small lattice12 set (cocircular and collinear data:
// the Delaunay triangulation is not unique, nodes on a Delaunay edge) a few
// nodes keep ~5e-4 of the z range; pinned (max |diff| <= 1.1 x measured).
TEST_CASE("Surfer parity: gs.natural_neighbour surfer_compatible blanks like Surfer (V-F9)",
          "[parity][surfer][methods]") {
    struct Pin {
        const char* name;
        double max_gap;   // measured max |Workbench - Surfer| on the common nodes (0 = tight everywhere)
    };
    for (const Pin& pin : {Pin{"smoke_natural_neighbor", 0.0}, Pin{"gsd_nn_diablo_fine", 0.0},
                           Pin{"gsd_nn_diablo_rect", 0.0}, Pin{"gsd_nn_lat12_fine", 0.002905},
                           Pin{"gsd_nn_lat12_rect", 0.003756}}) {
        const json fx = load(pin.name);
        const auto S = arr(fx.at("surfer").at("estimate"));
        const auto on_grid = run(fx, true), off_grid = run(fx, false);
        const Diff on = diff(on_grid, S, tight(fx)), off = diff(off_grid, S, tight(fx));
        INFO(pin.name << ": surfer_compatible max |diff| " << on.max_abs << " (" << on.compared - on.within
                      << " nodes beyond tight), blank mismatches " << on.surfer_blank_only << " / "
                      << on.ours_blank_only << "; Gridding Studio blank mismatches " << off.surfer_blank_only
                      << " / " << off.ours_blank_only);
        CHECK(on.surfer_blank_only == 0);
        CHECK(on.ours_blank_only == 0);
        if (pin.max_gap == 0.0) CHECK(on.within == on.compared);
        else CHECK(on.max_abs <= 1.1 * pin.max_gap);
        CHECK(off.surfer_blank_only > 0);   // nodes near the hull that Surfer leaves blank
        CHECK(off.ours_blank_only == 0);
        // the option only blanks: every value it keeps equals Gridding Studio's
        for (std::size_t k = 0; k < on_grid.size(); ++k)
            if (std::isfinite(on_grid[k])) CHECK(on_grid[k] == off_grid[k]);
    }
}

// Minimum curvature (V-F5): surfer_compatible (residual of a datum against the
// trend plane at its own location, ghost node outside a data-holding edge node
// on the plane; Gridding Studio dc72a24) reproduces Surfer's converged grids:
// diablo11 (14 of 20 data outside the grid) to the tight tolerance, lattice12
// (every datum on a node) to ~1e-6 of the z range. Data outside the grid act
// only through the trend plane in Surfer, so use_outside_data (ExtendGrid) is
// not Surfer's rule: with surfer_compatible it moves diablo11 away again (318).
// The cover grid keeps 1.2 % (Surfer MaxResidual 0.01 there: Surfer stops early,
// surfer-compare REPORT). Gridding Studio's formulation and use_outside_data
// alone stay pinned (±10 %) so a change shows up.
TEST_CASE("Surfer parity: gs.min_curvature surfer_compatible reproduces Surfer (V-F5)", "[parity][surfer][methods]") {
    struct Pin {
        const char* name;
        double gs_gap, outside_gap;   // max |Workbench - Surfer|, Gridding Studio formulation
        double surfer_rel;            // surfer_compatible: max |diff| / z range (upper bound)
        double both_gap;              // surfer_compatible + use_outside_data (0 = same as surfer_compatible)
    };
    for (const Pin& pin : {Pin{"w4_mc_diablo11_conv", 463.2, 276.5, 1e-6, 318.1},
                           Pin{"w4_mc_diablo_cover_conv", 43.7, 43.7, 0.0128, 0.0},
                           Pin{"gsd_mc_lat12_onnode", 6.45, 6.45, 2e-6, 0.0}}) {
        const json fx = load(pin.name);
        const auto S = arr(fx.at("surfer").at("estimate"));
        const double zr = fx.at("z_range").get<double>();
        const auto gs = run_mc(fx, false), ext = run_mc(fx, true);
        const auto sc = run_mc(fx, false, true), both = run_mc(fx, true, true);
        const Diff off = diff(gs, S, tight(fx)), on = diff(ext, S, tight(fx));
        const Diff dsc = diff(sc, S, tight(fx)), dboth = diff(both, S, tight(fx));
        INFO(pin.name << ": Gridding Studio " << off.max_abs << ", use_outside_data " << on.max_abs
                      << ", surfer_compatible " << dsc.max_abs << " (rel " << dsc.max_abs / zr << ", " << dsc.within
                      << "/" << dsc.compared << " tight), both " << dboth.max_abs);
        CHECK(std::abs(off.max_abs - pin.gs_gap) <= 0.1 * pin.gs_gap);
        CHECK(std::abs(on.max_abs - pin.outside_gap) <= 0.1 * pin.outside_gap);
        if (pin.gs_gap == pin.outside_gap) CHECK(gs == ext);   // all data inside: the option changes nothing
        CHECK(dsc.max_abs <= pin.surfer_rel * zr);
        if (pin.surfer_rel <= 1e-6) CHECK(dsc.within == dsc.compared);
        CHECK(dsc.max_abs < 0.5 * off.max_abs);
        if (pin.both_gap == 0.0) CHECK(dboth.max_abs <= pin.surfer_rel * zr);
        else CHECK(std::abs(dboth.max_abs - pin.both_gap) <= 0.1 * pin.both_gap);
    }
}

// Prints every fixture's gaps in both modes (hidden; for re-pinning after a change).
TEST_CASE("Surfer parity: measure", "[parity][surfer][methods][.measure]") {
    for (const auto& e : fs::directory_iterator(kFixtures)) {
        const json fx = json::parse(std::ifstream(e.path()));
        if (fx.at("method") == "kriging") continue;
        const auto S = arr(fx.at("surfer").at("estimate"));
        const bool mc = fx.at("method") == "min_curvature";
        for (int mode = 0; mode < (mc ? 4 : 2); ++mode) {
            const bool sc = (mode & 1) != 0;
            const Diff d = diff(mc ? run_mc(fx, sc, (mode & 2) != 0) : run(fx, sc), S, tight(fx));
            WARN(fx.at("name").get<std::string>() << " surfer_compatible=" << sc << " mc_surfer_formulation="
                 << ((mode & 2) != 0) << " max_abs=" << d.max_abs
                 << " rel=" << d.max_abs / fx.at("z_range").get<double>() << " within=" << d.within << "/"
                 << d.compared << " surfer_blank_only=" << d.surfer_blank_only
                 << " ours_blank_only=" << d.ours_blank_only);
        }
    }
}

// V-F3: Surfer's 8-sector search resolves data lying exactly on a sector
// boundary (here |dx| == |dy| in double) differently at some nodes. gs.kriging2d
// matches Surfer to the tight tolerance everywhere else; every mismatching node
// has such a datum. No deterministic tie rule reproduces all of Surfer's choices
// (tools/validation/sector_ties.py: half-open either way, axis/diagonal rules,
// rotated frames, asin/acos/atan angle formulas, float32 and offset coordinates
// were tried), so the copied code keeps Gridding Studio's rule (decision D48).
TEST_CASE("Surfer parity: sector-boundary ties are the only 8-sector difference (V-F3)",
          "[parity][surfer][methods]") {
    const json fx = load("w4_search_diablo11_oct_M");
    const auto pts = validation::points_of(fx.at("points"));
    validation::KrigingCase kc;
    json req = fx;
    req["variance_includes_error_nugget"] = true;
    REQUIRE(validation::make_kriging_case(req, pts, kc).empty());
    auto est = registry().create<engines::IEstimator>(engines::ids::kGsKriging);
    REQUIRE(est);
    JobContext ctx;
    auto g = est->run(kc.data, kc.model, kc.params, kc.def, ctx);
    REQUIRE(g);
    const auto& E = *g->band("estimate");
    const auto S = arr(fx.at("surfer").at("estimate"));
    const double tol = tight(fx);
    int match = 0, tie_nodes = 0;
    for (int r = 0; r < kc.def.ny; ++r) {
        for (int c = 0; c < kc.def.nx; ++c) {
            const std::size_t k = static_cast<std::size_t>(r * kc.def.nx + c);
            if (std::abs(E[k] - S[k]) <= tol) {
                ++match;
                continue;
            }
            // a mismatching node has a datum exactly on a 45° sector boundary
            const double x = kc.def.xmn + c * kc.def.xsiz, y = kc.def.ymn + r * kc.def.ysiz;
            bool tie = false;
            for (const auto& p : pts) {
                const double dx = p[0] - x, dy = p[1] - y;
                tie = tie || (dx != 0.0 && std::abs(dx) == std::abs(dy));
            }
            INFO("node (" << r << "," << c << ") differs by " << std::abs(E[k] - S[k]));
            CHECK(tie);
            tie_nodes += tie ? 1 : 0;
        }
    }
    CHECK(match == 113);
    CHECK(tie_nodes == 8);
}
