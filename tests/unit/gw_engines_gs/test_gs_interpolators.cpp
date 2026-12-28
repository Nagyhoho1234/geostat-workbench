// Unit tests of the Gridding Studio interpolator adapters (leftovers round,
// E-G-10 / E-D-3): gs.idw, gs.shepard, gs.min_curvature, gs.rbf,
// gs.natural_neighbour, gs.nearest_neighbour, gs.moving_average,
// gs.polynomial, gs.local_polynomial, gs.triangulation.
//
// For every method the service output is compared with the copied gs_gridding
// function called directly on the same samples and grid, with a config built
// here by hand from the documented option mapping (exact: bit-identical
// values, NaN where Gridding Studio writes NoData). Where Gridding Studio's
// golden fixtures (tests/golden_math/data, imported verbatim under
// tests/imported/gridding/golden_math/data) give reference grids, the service
// is compared with those too, at Gridding Studio's own tolerances.
#include "gs_bridge.hpp"
#include "gs_interpolators.hpp"

#include "gw/engines/services.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <random>
#include <string>

using namespace gw;
using namespace gw::engines;
namespace gg = gs::gridding;
using json = nlohmann::json;

namespace {

ServiceRegistry& registry() {
    static ServiceRegistry r;
    static const bool once = [] {
        register_gs_services(r);
        return true;
    }();
    (void)once;
    return r;
}

Dataset dataset_of(const std::vector<gg::PipelinePoint>& pts) {
    Dataset d;
    d.name = "pts";
    Column x{"x", {}}, y{"y", {}}, v{"v", {}};
    for (const auto& p : pts) {
        x.values.push_back(p.x);
        y.values.push_back(p.y);
        v.values.push_back(p.z);
    }
    d.columns = {x, y, v};
    d.roles[ColumnRole::X] = {0};
    d.roles[ColumnRole::Y] = {1};
    d.roles[ColumnRole::Variable] = {2};
    return d;
}

std::vector<gg::PipelinePoint> synthetic(std::size_t n, std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 100.0);
    std::vector<gg::PipelinePoint> pts;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = u(rng), y = u(rng);
        pts.push_back({x, y, std::sin(x / 15.0) + 0.5 * std::cos(y / 9.0) + 0.01 * u(rng)});
    }
    return pts;
}

GridDef grid_def(std::int64_t nx, std::int64_t ny, double xmn, double ymn, double xs, double ys) {
    GridDef g;
    g.nx = nx;
    g.ny = ny;
    g.nz = 1;
    g.xmn = xmn;
    g.ymn = ymn;
    g.zmn = 0.0;
    g.xsiz = xs;
    g.ysiz = ys;
    g.zsiz = 1.0;
    return g;
}

Grid run_service(std::string_view id, const Dataset& d, const GridDef& def, const json& options,
                 std::vector<std::string>* notes = nullptr) {
    auto svc = registry().create<IInterpolator>(id);
    REQUIRE(svc);
    InterpParams p;
    p.variable = "v";
    p.options = options;
    JobContext ctx;
    auto g = svc->run(d, p, def, ctx);
    INFO(std::string(id) << ": " << (g ? std::string() : g.error().message));
    REQUIRE(g);
    REQUIRE(g->band_names == std::vector<std::string>{"estimate"});
    if (notes) *notes = svc->run_notes();
    return std::move(*g);
}

// Bit-identical, NaN for NoData.
void require_same(const Grid& g, const gs::core::Grid2D& ref) {
    REQUIRE(g.bands.front().size() == ref.z.size());
    std::size_t diff = 0, nan = 0;
    for (std::size_t k = 0; k < ref.z.size(); ++k) {
        const double want = gsadapt::nodata_to_nan(ref.z[k]);
        const double got = g.bands.front()[k];
        if (std::isnan(want)) {
            ++nan;
            diff += std::isnan(got) ? 0u : 1u;
        } else {
            diff += got == want ? 0 : 1;
        }
    }
    INFO("NoData nodes: " << nan);
    CHECK(diff == 0);
}

double max_abs_diff(const Grid& g, const json& rows) {
    double m = 0.0;
    const auto nx = static_cast<std::size_t>(g.def.nx);
    for (std::size_t r = 0; r < rows.size(); ++r)
        for (std::size_t c = 0; c < rows[r].size(); ++c)
            m = std::max(m, std::abs(g.bands.front()[r * nx + c] - rows[r][c].get<double>()));
    return m;
}

json load(const char* name) {
    std::ifstream in(std::string(GW_GS_GOLDEN_DIR) + "/" + name);
    REQUIRE(in.good());
    return json::parse(in);
}

std::vector<gg::PipelinePoint> samples_of(const json& s) {
    std::vector<gg::PipelinePoint> pts;
    for (std::size_t i = 0; i < s["x"].size(); ++i)
        pts.push_back({s["x"][i].get<double>(), s["y"][i].get<double>(), s["z"][i].get<double>()});
    return pts;
}

struct Fixture {
    std::vector<gg::PipelinePoint> pts = synthetic(80, 4242);
    Dataset data = dataset_of(pts);
    GridDef def = grid_def(26, 21, 2.0, 3.0, 4.0, 5.0);
    gs::core::GridGeometry geom = *def.to_gs2d();
    JobContext ctx;
};

}  // namespace

TEST_CASE("interpolators: registered with kind, titles and gs.idw as the default", "[gw_engines][gs][interp]") {
    auto& r = registry();
    const auto list = r.list(ServiceKind::Interpolator);
    REQUIRE(list.size() == 10);
    REQUIRE(r.default_id(ServiceKind::Interpolator) == std::string(ids::kGsIdw));
    for (const auto& info : list) {
        auto svc = r.create<IInterpolator>(info.id);
        REQUIRE(svc);
        CHECK(svc->id() == info.id);
        // Defaults resolve to themselves.
        auto def = resolve_interpolation_options(svc->parameters(), json::object());
        REQUIRE(def);
        CHECK(def->size() == svc->parameters().size());
    }
    CHECK(service_kind_name(ServiceKind::Interpolator) == "interpolator");
}

TEST_CASE("interpolators: option resolution refuses bad options", "[gw_engines][gs][interp]") {
    auto svc = registry().create<IInterpolator>(ids::kGsIdw);
    const auto ps = svc->parameters();
    CHECK(!resolve_interpolation_options(ps, json{{"nonsense", 1}}));
    CHECK(!resolve_interpolation_options(ps, json{{"power", "two"}}));
    CHECK(!resolve_interpolation_options(ps, json{{"power", -1.0}}));
    CHECK(!resolve_interpolation_options(ps, json{{"max_data", 2.5}}));
    CHECK(!resolve_interpolation_options(ps, json::array()));
    auto ok = resolve_interpolation_options(ps, json{{"power", 3}});
    REQUIRE(ok);
    CHECK((*ok)["power"].get<double>() == 3.0);
    CHECK((*ok)["max_data"].is_number_integer());
    auto rbf = registry().create<IInterpolator>(ids::kGsRbf);
    CHECK(!resolve_interpolation_options(rbf->parameters(), json{{"kernel", "gaussian"}}));
    CHECK(resolve_interpolation_options(rbf->parameters(), json{{"kernel", "multilog"}}));

    // A refused option fails the run with gw.engines.bad_option.
    Fixture f;
    InterpParams p;
    p.variable = "v";
    p.options = json{{"power", 0.0}};
    auto g = svc->run(f.data, p, f.def, f.ctx);
    REQUIRE(!g);
    CHECK(detail_code(g.error()) == kBadOption);
}

TEST_CASE("interpolators: 2D only", "[gw_engines][gs][interp]") {
    Fixture f;
    GridDef g3 = f.def;
    g3.nz = 3;
    auto svc = registry().create<IInterpolator>(ids::kGsIdw);
    InterpParams p;
    p.variable = "v";
    CHECK(!svc->run(f.data, p, g3, f.ctx));
}

TEST_CASE("gs.idw equals grid_idw", "[gw_engines][gs][interp]") {
    Fixture f;
    std::vector<std::string> notes;
    const json o{{"power", 3.0}, {"smoothing", 0.5}, {"anisotropy_ratio", 2.0}, {"anisotropy_azimuth", 30.0},
                 {"search_radius", 40.0}, {"max_data", 12}};
    const Grid g = run_service(ids::kGsIdw, f.data, f.def, o, &notes);
    gg::IdwConfig c;
    c.power = 3.0;
    c.smooth = 0.5;
    c.anisotropy = {2.0, 60.0};   // azimuth 30 (CW from north) = 60 CCW from east
    c.search_radius = 40.0;
    c.max_neighbors = 12;
    auto ref = gg::grid_idw(f.pts, f.geom, c, f.ctx);
    REQUIRE(ref);
    require_same(g, *ref);
    bool aniso_note = false;
    for (const auto& n : notes) aniso_note = aniso_note || n.find("Gridding Studio angle 60") != std::string::npos;
    CHECK(aniso_note);
}

TEST_CASE("gs.shepard equals grid_modified_shepard", "[gw_engines][gs][interp]") {
    Fixture f;
    const Grid g = run_service(ids::kGsShepard, f.data, f.def, json{{"nq", 10}, {"nw", 15}, {"smoothing", 0.1}});
    gg::ShepardConfig c;
    c.nq = 10;
    c.nw = 15;
    c.smoothing = 0.1;
    auto ref = gg::grid_modified_shepard(f.pts, f.geom, c, f.ctx);
    REQUIRE(ref);
    require_same(g, *ref);
}

TEST_CASE("gs.min_curvature equals grid_minimum_curvature", "[gw_engines][gs][interp]") {
    Fixture f;
    std::vector<std::string> notes;
    const Grid g = run_service(ids::kGsMinCurvature, f.data, f.def,
                               json{{"internal_tension", 0.25}, {"tolerance", 1e-6}, {"max_iterations", 3000}}, &notes);
    gg::MinCurvatureConfig c;
    c.geom = f.geom;
    c.internal_tension = 0.25;
    c.tolerance = 1e-6;
    c.max_iterations = 3000;
    auto ref = gg::grid_minimum_curvature(f.pts, c, f.ctx);
    REQUIRE(ref);
    require_same(g, ref->grid);
    REQUIRE(!notes.empty());
    CHECK(notes.front().find(ref->converged ? "converged after" : "NOT converged") != std::string::npos);
}

TEST_CASE("gs.rbf equals grid_rbf", "[gw_engines][gs][interp]") {
    Fixture f;
    const Grid g = run_service(ids::kGsRbf, f.data, f.def,
                               json{{"kernel", "multiquadric"}, {"r_squared", 50.0}, {"anisotropy_ratio", 1.5},
                                    {"anisotropy_azimuth", 120.0}});
    gg::RbfConfig c;
    c.kernel = gg::RbfKernel::Multiquadric;
    c.auto_r_squared = false;
    c.r_squared = 50.0;
    c.anisotropy = {1.5, 150.0};   // 90 - 120 = -30 -> 150
    auto ref = gg::grid_rbf(f.pts, f.geom, c, &f.ctx);
    REQUIRE(ref);
    require_same(g, *ref);
    // r_squared 0 = automatic; thin-plate spline.
    const Grid t = run_service(ids::kGsRbf, f.data, f.def, json{{"kernel", "thin_plate_spline"}});
    gg::RbfConfig ct;
    ct.kernel = gg::RbfKernel::ThinPlateSpline;
    auto reft = gg::grid_rbf(f.pts, f.geom, ct, &f.ctx);
    REQUIRE(reft);
    require_same(t, *reft);
}

TEST_CASE("gs.natural_neighbour and gs.triangulation equal their gs_gridding functions", "[gw_engines][gs][interp]") {
    Fixture f;
    const Grid n = run_service(ids::kGsNaturalNeighbour, f.data, f.def, json::object());
    auto refn = gg::grid_natural_neighbor(f.pts, f.geom, gg::NatNeighConfig{}, f.ctx);
    REQUIRE(refn);
    require_same(n, *refn);
    const Grid t = run_service(ids::kGsTriangulation, f.data, f.def, json::object());
    auto reft = gg::grid_triangulation(f.pts, f.geom, gg::TriangConfig{}, f.ctx);
    REQUIRE(reft);
    require_same(t, *reft);
    // Outside the convex hull both leave nodes blank: NaN in the Workbench grid.
    std::size_t nan = 0;
    for (double v : t.bands.front()) nan += std::isnan(v) ? 1u : 0u;
    CHECK(nan > 0);
}

TEST_CASE("gs.nearest_neighbour and gs.moving_average equal their gs_gridding functions", "[gw_engines][gs][interp]") {
    Fixture f;
    std::vector<std::string> notes;
    const Grid n = run_service(ids::kGsNearestNeighbour, f.data, f.def, json{{"search_radius", 6.0}}, &notes);
    gg::NearestNeighborConfig cn;
    cn.search_radius = 6.0;
    auto refn = gg::grid_nearest_neighbor(f.pts, f.geom, cn, f.ctx);
    REQUIRE(refn);
    require_same(n, *refn);
    bool blank_note = false;
    for (const auto& s : notes) blank_note = blank_note || s.find("left blank") != std::string::npos;
    CHECK(blank_note);

    const Grid m = run_service(ids::kGsMovingAverage, f.data, f.def,
                               json{{"search_radius", 20.0}, {"radius_minor", 10.0}, {"anisotropy_azimuth", 45.0},
                                    {"min_data", 3}, {"max_data", 8}});
    gg::MovingAverageConfig cm;
    cm.search_radius = 20.0;
    cm.radius_minor = 10.0;
    // ratio 1: isotropic, the azimuth is not passed on (Gridding Studio's default angle 0)
    cm.min_neighbors = 3;
    cm.max_neighbors = 8;
    auto refm = gg::grid_moving_average(f.pts, f.geom, cm, f.ctx);
    REQUIRE(refm);
    require_same(m, *refm);
}

TEST_CASE("gs.polynomial and gs.local_polynomial equal their gs_gridding functions", "[gw_engines][gs][interp]") {
    Fixture f;
    const Grid p = run_service(ids::kGsPolynomial, f.data, f.def, json{{"degree", 3}, {"max_x_order", 2}});
    gg::PolynomialConfig cp;
    cp.degree = 3;
    cp.px = 2;
    auto refp = gg::grid_polynomial_regression(f.pts, f.geom, cp, &f.ctx);
    REQUIRE(refp);
    require_same(p, *refp);

    const Grid l = run_service(ids::kGsLocalPolynomial, f.data, f.def,
                               json{{"order", 1}, {"search_radius", 30.0}, {"weight_power", 1.5}, {"max_data", 20}});
    gg::LocalPolynomialConfig cl;
    cl.order = 1;
    cl.search_radius = 30.0;
    cl.weight_power = 1.5;
    cl.max_neighbors = 20;
    auto refl = gg::grid_local_polynomial(f.pts, f.geom, cl, f.ctx);
    REQUIRE(refl);
    require_same(l, *refl);
}

TEST_CASE("interpolators: trimming and missing values as gs.kriging2d", "[gw_engines][gs][interp]") {
    Fixture f;
    Dataset d = f.data;
    d.columns[2].values[0] = std::nan("");
    InterpParams p;
    p.variable = "v";
    p.tmax = 0.5;   // value >= tmax dropped
    auto svc = registry().create<IInterpolator>(ids::kGsIdw);
    JobContext ctx;
    auto g = svc->run(d, p, f.def, ctx);
    REQUIRE(g);
    std::vector<gg::PipelinePoint> kept;
    for (std::size_t i = 1; i < f.pts.size(); ++i)
        if (f.pts[i].z < 0.5) kept.push_back(f.pts[i]);
    auto ref = gg::grid_idw(kept, f.geom, gg::IdwConfig{}, ctx);
    REQUIRE(ref);
    require_same(*g, *ref);
}

// ---- Gridding Studio golden fixtures (tests/golden_math, T-128) -------------------------------------
TEST_CASE("gs.idw and gs.rbf reproduce Gridding Studio's G-01 reference grids", "[gw_engines][gs][interp][golden]") {
    const json j = load("g01_exact_interp.json");
    const Dataset d = dataset_of(samples_of(j["sample_points"]));
    const GridDef def = grid_def(11, 11, 0.0, 0.0, 0.1, 0.1);   // nodes 0, 0.1, …, 1 (G-01 grid)
    const Grid idw = run_service(ids::kGsIdw, d, def,
                                 json{{"power", j["idw"]["power"]}, {"smoothing", j["idw"]["smooth"]}});
    CHECK(max_abs_diff(idw, j["grid"]["idw"]) < 1e-9);   // T-128 tolerance
    const Grid mq = run_service(ids::kGsRbf, d, def,
                                json{{"kernel", "multiquadric"}, {"r_squared", j["rbf"]["r2_default"]}});
    CHECK(max_abs_diff(mq, j["grid"]["rbf_mq"]) < 1e-7);   // T-128 tolerance
}

TEST_CASE("gs.polynomial and gs.local_polynomial reproduce G-02 (quadratic drift)", "[gw_engines][gs][interp][golden]") {
    const json j = load("g02_polynomial_drift.json");
    const Dataset d = dataset_of(samples_of(j["samples"]));
    const auto& gj = j["grid"];
    const auto nx = gj["cols"].get<std::int64_t>(), ny = gj["rows"].get<std::int64_t>();
    const GridDef def = grid_def(nx, ny, gj["xmin"].get<double>(), gj["ymin"].get<double>(), gj["dx"].get<double>(),
                                 gj["dy"].get<double>());
    const Grid p = run_service(ids::kGsPolynomial, d, def, json{{"degree", 2}});
    CHECK(max_abs_diff(p, gj["z"]) < 1e-10);   // T-128 tolerance
    const Grid l = run_service(ids::kGsLocalPolynomial, d, def, json{{"order", 2}});
    CHECK(max_abs_diff(l, gj["z"]) < 1e-9);
}

// ---- review services M8: gs.kriging2d says what it reinterprets ---------------------------------------
TEST_CASE("gs.kriging2d: run notes for min data 0, block counts, drift column, cross-validation blocks",
          "[gw_engines][gs][m8]") {
    Fixture f;
    VariogramModel m;
    Structure st;
    st.type = StructureType::Spherical;
    st.sill = 1.0;
    st.length = 30.0;
    m.structures = {st};
    auto est = registry().create<IEstimator>(ids::kGsKriging);
    REQUIRE(est);
    KrigeParams kp;
    kp.variable = "v";
    kp.search.min_data = 0;
    kp.search.max_data = 12;
    kp.search.radii = {40.0, 40.0, 40.0};
    kp.block_discretization = {4, 4, 1};
    const auto has = [&](const char* text) {
        for (const auto& n : est->run_notes())
            if (n.find(text) != std::string::npos) return true;
        return false;
    };
    REQUIRE(est->run(f.data, m, kp, f.def, f.ctx));
    CHECK(has("min data 0 is used as 1"));
    CHECK(has("block discretisation 4x4x1"));
    REQUIRE(est->cross_validate(f.data, m, kp, f.ctx));
    CHECK(has("cross-validation estimates points"));
    // 3x3x1 and min data 1: nothing to say about them.
    kp.search.min_data = 1;
    kp.block_discretization = {3, 3, 1};
    REQUIRE(est->run(f.data, m, kp, f.def, f.ctx));
    CHECK(!has("min data"));
    CHECK(!has("block discretisation"));
    // External drift from a grid with a data column given too: the column is not used.
    auto drift = std::make_shared<Grid>();
    drift->def = f.def;
    drift->band_names = {"drift"};
    drift->bands = {std::vector<double>(static_cast<std::size_t>(f.def.cell_count()), 0.0)};
    for (std::size_t k = 0; k < drift->bands[0].size(); ++k) drift->bands[0][k] = 0.01 * static_cast<double>(k);
    kp.type = KrigeParams::Type::ExternalDrift;
    kp.drift_grid = drift;
    kp.external_drift_variable = "v";
    kp.block_discretization = {1, 1, 1};
    if (est->run(f.data, m, kp, f.def, f.ctx)) CHECK(has("data column 'v' is not used"));
}
