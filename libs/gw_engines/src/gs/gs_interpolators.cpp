// gs.idw, gs.shepard, gs.min_curvature, gs.rbf, gs.natural_neighbour,
// gs.nearest_neighbour, gs.moving_average, gs.polynomial, gs.local_polynomial,
// gs.triangulation — IInterpolator adapters around Gridding Studio's
// deterministic 2D gridders (leftovers round, E-G-10 / E-D-3).
//
// Each adapter extracts (x, y, value) samples like gs.kriging2d (missing values
// dropped, GSLIB trimming), converts the GridDef with GridDef::to_gs2d (2D
// grids only) and calls the copied gs_gridding function unchanged
// (grid_idw, grid_modified_shepard, grid_minimum_curvature, grid_rbf, …) with
// a config built from the resolved options. Differences from Surfer
// (docs/validation/findings.md V-F4, V-F5; decision D48) are selectable:
// every method but gs.polynomial and gs.triangulation takes `surfer_compatible`,
// gs.min_curvature also `use_outside_data` (default false = Gridding Studio's
// results unchanged),
// which switch on the GW-ADAPT behaviours of the copied code: RBF polynomial
// term and Surfer's default R^2 (reproduces Surfer); natural-neighbour
// blanking within 0.4 grid spacings of the hull (reproduces Surfer); minimum
// curvature residuals at the data and the edge ghost on the plane (reproduces
// Surfer's converged grids; use_outside_data, a lattice extended to the data
// outside the grid, is not Surfer's rule); Surfer's search boundary and
// (x, y) tie-break (IDW, nearest neighbour, moving average, local
// polynomial), Surfer's local-polynomial weight / order and Shepard Rq
// (Gridding Studio qa/surfer-bf; surfer-compare REPORT).
//
// Option conventions shared by the methods (InterpolationParam keys):
//   anisotropy_ratio     >= 1 (Gridding Studio rho)
//   anisotropy_azimuth   degrees clockwise from north (GSLIB azimuth, the
//                        Workbench convention); converted to Gridding
//                        Studio's angle (counter-clockwise from east)
//   search_radius        0 = unlimited; radius_minor 0 = search_radius
//   max_data             0 = all data; min_data (moving average)
// Faults and breaklines (ConstraintLine) are not exposed: the Workbench has no
// polyline objects to bind them to.
#if defined(GW_HAVE_GS_GRIDDING)

#include "gs_interpolators.hpp"

#include "gs_adapters.hpp"
#include "gs_bridge.hpp"

#include <cmath>
#include <cstdio>
#include <functional>
#include <utility>

namespace gw::engines::gsadapt {

namespace {

namespace gg = gs::gridding;
using P = InterpolationParam;
using json = nlohmann::json;

P num(std::string key, std::string label, double def, double lo, double hi, std::string help) {
    P p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = P::Type::Number;
    p.default_value = def;
    p.min = lo;
    p.max = hi;
    p.help = std::move(help);
    return p;
}
P integer(std::string key, std::string label, std::int64_t def, double lo, double hi, std::string help) {
    P p = num(std::move(key), std::move(label), 0.0, lo, hi, std::move(help));
    p.type = P::Type::Integer;
    p.default_value = def;
    return p;
}
P boolean(std::string key, std::string label, bool def, std::string help) {
    P p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = P::Type::Boolean;
    p.default_value = def;
    p.help = std::move(help);
    return p;
}
P choice(std::string key, std::string label, std::vector<std::string> choices, std::string help) {
    P p;
    p.key = std::move(key);
    p.label = std::move(label);
    p.type = P::Type::Choice;
    p.default_value = choices.front();
    p.choices = std::move(choices);
    p.help = std::move(help);
    return p;
}

constexpr double kBig = 1e300;

std::vector<P> anisotropy_params() {
    return {num("anisotropy_ratio", "Anisotropy ratio", 1.0, 1.0, 1e6,
                "Ratio of the major to the minor axis (>= 1; 1 = isotropic)"),
            num("anisotropy_azimuth", "Anisotropy azimuth", 0.0, -360.0, 360.0,
                "Direction of the major axis in degrees clockwise from north (GSLIB azimuth)")};
}
P search_radius_param() {
    return num("search_radius", "Search radius", 0.0, 0.0, kBig,
               "Largest anisotropic distance of a datum used at a node; 0 = unlimited");
}
P max_data_param() {
    return integer("max_data", "Max data", 0, 0, 1e9, "Use only the nearest N data at a node; 0 = all");
}
P duplicate_param(double def) {
    return num("duplicate_tolerance", "Duplicate tolerance", def, 0.0, kBig,
               "Data closer than this are treated as one point (the first is kept)");
}

double d(const json& o, const char* key) { return o.at(key).get<double>(); }
std::int64_t i(const json& o, const char* key) { return o.at(key).get<std::int64_t>(); }
std::size_t sz(const json& o, const char* key) { return static_cast<std::size_t>(i(o, key)); }

// Ratio 1 is isotropic whatever the azimuth: Gridding Studio's default (angle 0),
// so the copied code takes its unrotated path and the grid equals a default call.
gg::Anisotropy anisotropy(const json& o) {
    if (d(o, "anisotropy_ratio") == 1.0) return {};
    return {d(o, "anisotropy_ratio"), gs_angle_from_azimuth(d(o, "anisotropy_azimuth"))};
}

using RunFn = std::function<Result<gs::core::Grid2D>(std::span<const gg::PipelinePoint>, const gs::core::GridGeometry&,
                                                     const json& options, JobContext&, std::vector<std::string>& notes)>;

struct Method {
    std::string_view id;
    std::vector<P> params;
    RunFn run;
    bool anisotropic = false;
};

class GsInterpolator final : public IInterpolator {
public:
    explicit GsInterpolator(Method m) : m_(std::move(m)) {}
    std::string_view id() const override { return m_.id; }
    std::vector<InterpolationParam> parameters() const override { return m_.params; }
    std::vector<std::string> run_notes() const override { return notes_; }

    Result<Grid> run(const Dataset& data, const InterpParams& p, const GridDef& def, JobContext& ctx) override {
        notes_.clear();
        if (auto v = def.validate(); !v) return v.error();
        auto geom = def.to_gs2d();
        if (!geom) return geom.error();
        auto opts = resolve_interpolation_options(m_.params, p.options);
        if (!opts) return opts.error();
        auto smp = extract_samples(data, p.variable, p.tmin, p.tmax);
        if (!smp) return smp.error();
        if (m_.anisotropic && d(*opts, "anisotropy_ratio") != 1.0) {
            char buf[200];
            std::snprintf(buf, sizeof buf,
                          "anisotropy azimuth %.10g deg (clockwise from north) = Gridding Studio angle %.10g deg "
                          "(counter-clockwise from east), ratio %.10g",
                          d(*opts, "anisotropy_azimuth"), gs_angle_from_azimuth(d(*opts, "anisotropy_azimuth")),
                          d(*opts, "anisotropy_ratio"));
            notes_.emplace_back(buf);
        }
        auto g = m_.run(smp->points, *geom, *opts, ctx, notes_);
        if (!g) return with_cancel_code(g.error());   // review L2: Cancelled stays Cancelled
        Grid out;
        out.def = def;
        std::vector<double> e(g->z.size());
        std::size_t blank = 0;
        for (std::size_t k = 0; k < e.size(); ++k) {
            e[k] = nodata_to_nan(g->z[k]);
            blank += std::isnan(e[k]) ? 1u : 0u;
        }
        if (blank > 0)
            notes_.push_back(std::string(m_.id) + ": " + std::to_string(blank) + " of " + std::to_string(e.size()) +
                             " nodes left blank (no data within the search)");
        out.band_names.push_back("estimate");
        out.bands.push_back(std::move(e));
        return out;
    }

private:
    Method m_;
    std::vector<std::string> notes_;
};

// ---- the methods --------------------------------------------------------------------------------
Method idw() {
    std::vector<P> ps{num("power", "Power", 2.0, 1e-9, 100.0, "Weights 1 / d^power (> 0)"),
                      num("smoothing", "Smoothing", 0.0, 0.0, kBig,
                          "sigma in d = sqrt(h^2 + sigma^2); 0 = exact interpolator")};
    for (auto& a : anisotropy_params()) ps.push_back(std::move(a));
    ps.push_back(search_radius_param());
    ps.push_back(max_data_param());
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Surfer's search: data exactly on the search radius are excluded (Surfer's single-precision "
                         "1 / R test) and equally distant data are ranked by smaller x, then smaller y; off = "
                         "Gridding Studio (data on the radius included, ties by input order)"));
    return {ids::kGsIdw, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_idw(s, geom, idw_config(o), ctx);
            },
            true};
}

Method shepard() {
    return {ids::kGsShepard,
            {integer("nq", "Quadratic neighbours (NQ)", 13, 1, 1e6,
                     "Neighbours of a datum in its local weighted least-squares quadratic (Renka: 13)"),
             integer("nw", "Weight neighbours (NW)", 19, 1, 1e6,
                     "The NW-th nearest neighbour sets a datum's weight radius (Renka: 19)"),
             num("smoothing", "Smoothing", 0.0, 0.0, kBig, "0 = exact interpolator"), duplicate_param(1e-9),
             boolean("surfer_compatible", "Surfer-compatible", false,
                     "Surfer's nodal-fit radius Rq = 1.01 x the distance to the NQ-th neighbour; off = Gridding "
                     "Studio (Renka: the distance to the (NQ + 1)-th neighbour)")},
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_modified_shepard(s, geom, shepard_config(o), ctx);
            }};
}

Method min_curvature() {
    return {ids::kGsMinCurvature,
            {num("internal_tension", "Internal tension", 0.0, 0.0, 1.0, "0 = minimum curvature, 1 = harmonic"),
             num("boundary_tension", "Boundary tension", 0.0, 0.0, 1.0, "Tension at the grid edges"),
             num("relaxation", "Relaxation (omega)", 1.5, 1e-6, 1.999999, "SOR over-relaxation, in (0, 2)"),
             num("tolerance", "Max residual", 1e-5, 0.0, kBig, "Stop when no node changes more than this"),
             integer("max_iterations", "Max iterations", 5000, 1, 1e9, "Sweeps per lattice level"),
             boolean("multi_lattice", "Coarse-to-fine start", true, "Initialise from coarser lattices"),
             boolean("relative_tolerance", "Relative tolerance", false,
                     "Max residual is a fraction of the data range instead of an absolute value"),
             boolean("use_outside_data", "Use data outside the grid", false,
                     "Solve on a lattice extended to every datum (same spacing) and crop it; off = Gridding "
                     "Studio (data beyond half a cell outside the grid act only through the trend plane). Not "
                     "Surfer's rule: Surfer also uses them only through the plane; for Surfer's grids use "
                     "surfer_compatible alone (docs/validation/findings.md V-F5)"),
             boolean("surfer_compatible", "Surfer-compatible", false,
                     "Surfer's formulation: a datum's residual is taken against the trend plane at its own "
                     "location, and the ghost node outside a data-holding edge node lies on the plane; off = "
                     "Gridding Studio (residual at the node, Smith-Wessel edge extrapolation). Reproduces Surfer's "
                     "converged grids with zero tension (docs/validation/findings.md V-F5)")},
            [](auto s, const auto& geom, const json& o, JobContext& ctx, std::vector<std::string>& notes)
                -> Result<gs::core::Grid2D> {
                auto r = gg::grid_minimum_curvature(s, min_curvature_config(o, geom), ctx);
                if (!r) return r.error();
                char buf[260];
                std::snprintf(buf, sizeof buf, "minimum curvature: %s after %d iterations (max change %.6g, tolerance %.6g)",
                              r->converged ? "converged" : "NOT converged", r->iterations, r->final_delta,
                              r->effective_tolerance);
                notes.emplace_back(buf);
                if (o.at("surfer_compatible").get<bool>())
                    notes.emplace_back("minimum curvature (Surfer-compatible): residuals at the data locations, "
                                       "ghost of a fixed edge node on the trend plane (docs/validation/findings.md "
                                       "V-F5)");
                if (o.at("use_outside_data").get<bool>()) {
                    std::snprintf(buf, sizeof buf,
                                  "minimum curvature: solved on %llu x %llu nodes extended to the data outside the "
                                  "grid; Surfer uses those data only through the trend plane, so this is not "
                                  "Surfer's rule (docs/validation/findings.md V-F5)",
                                  static_cast<unsigned long long>(r->extended_cols),
                                  static_cast<unsigned long long>(r->extended_rows));
                    notes.emplace_back(buf);
                } else {
                    notes.emplace_back("minimum curvature: data more than half a cell outside the grid act only "
                                       "through the trend plane (Gridding Studio and Surfer; "
                                       "docs/validation/findings.md V-F5)");
                }
                return std::move(r->grid);
            }};
}

Method rbf() {
    std::vector<P> ps{choice("kernel", "Basis function",
                             {"multiquadric", "inverse_multiquadric", "multilog", "natural_cubic", "thin_plate_spline"},
                             "Radial basis function"),
                      num("r_squared", "R^2 (shape)", 0.0, 0.0, kBig,
                          "Smoothing / shape parameter R^2; 0 = automatic (diagonal^2 / (25 n))")};
    for (auto& a : anisotropy_params()) ps.push_back(std::move(a));
    ps.push_back(boolean("merge_duplicates", "Average duplicates", false,
                         "Average the values of coincident data (otherwise they are refused)"));
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Surfer's interpolant: a constant term (multiquadric, inverse multiquadric) or a linear "
                         "term (multilog, natural cubic, thin plate) with its side conditions, and Surfer's "
                         "automatic R^2 (data extent, two significant digits); off = Gridding Studio"));
    return {ids::kGsRbf, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, std::vector<std::string>& notes)
                -> Result<gs::core::Grid2D> {
                const auto cfg = rbf_config(o);
                const bool surfer = cfg.r_squared_rule == gg::RbfRSquaredRule::Surfer;
                auto fit = gg::fit_rbf(s, cfg, &ctx);
                if (!fit) return fit.error();
                char buf[200];
                if (cfg.auto_r_squared) {
                    std::snprintf(buf, sizeof buf, "RBF: R^2 automatic = %.10g (%s)", fit->r_squared,
                                  surfer ? "Surfer: data-extent diagonal^2 / (25 n), two significant digits"
                                         : "Gridding Studio: diagonal^2 / (25 n)");
                    notes.emplace_back(buf);
                }
                notes.emplace_back(cfg.polynomial == gg::RbfPolynomial::Constant
                                       ? "RBF (Surfer-compatible): constant term, sum of weights = 0"
                                   : cfg.polynomial == gg::RbfPolynomial::Linear
                                       ? "RBF (Surfer-compatible): linear term c + a x + b y with its side conditions"
                                       : "RBF: no polynomial term (Gridding Studio); surfer_compatible adds Surfer's "
                                         "(docs/validation/findings.md V-F4)");
                return gg::evaluate_rbf_grid(*fit, geom, &ctx);
            },
            true};
}

Method natural_neighbour() {
    std::vector<P> ps = anisotropy_params();
    ps.push_back(duplicate_param(1e-9));
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Blank nodes closer than 0.4 grid cells to the convex hull of the data, as Surfer does; "
                         "off = Gridding Studio (every node inside the hull, boundary included, is interpolated)"));
    return {ids::kGsNaturalNeighbour, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, std::vector<std::string>& notes)
                -> Result<gs::core::Grid2D> {
                const auto cfg = natural_neighbour_config(o);
                if (cfg.hull_margin_cells > 0.0)
                    notes.emplace_back("natural neighbour (Surfer-compatible): nodes closer than 0.4 grid cells to "
                                       "the convex hull are blank (docs/validation/findings.md V-F9)");
                return gg::grid_natural_neighbor(s, geom, cfg, ctx);
            },
            true};
}

Method nearest_neighbour() {
    std::vector<P> ps = anisotropy_params();
    ps.push_back(search_radius_param());
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Surfer's search: data exactly on the search ellipse are excluded and equally distant data "
                         "are ranked by smaller x, then smaller y; off = Gridding Studio (ties by input order). "
                         "Surfer ignores anisotropy for this method; set it to 1 to match Surfer"));
    return {ids::kGsNearestNeighbour, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_nearest_neighbor(s, geom, nearest_neighbour_config(o), ctx);
            },
            true};
}

Method moving_average() {
    std::vector<P> ps = anisotropy_params();
    ps.push_back(search_radius_param());
    ps.push_back(num("radius_minor", "Minor search radius", 0.0, 0.0, kBig, "0 = the search radius"));
    ps.push_back(integer("min_data", "Min data", 1, 1, 1e9, "Fewer data in the ellipse leave the node blank"));
    ps.push_back(max_data_param());
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Surfer's search: data exactly on the search ellipse are excluded (Surfer's single-precision "
                         "1 / R test); off = Gridding Studio (included)"));
    return {ids::kGsMovingAverage, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_moving_average(s, geom, moving_average_config(o), ctx);
            },
            true};
}

Method polynomial() {
    return {ids::kGsPolynomial,
            {integer("degree", "Degree", 2, 1, 10, "Total degree of the trend surface"),
             integer("max_x_order", "Max X order", 0, 0, 10, "Highest power of x; 0 = degree"),
             integer("max_y_order", "Max Y order", 0, 0, 10, "Highest power of y; 0 = degree"),
             integer("max_total_order", "Max total order", 0, 0, 20, "Highest power of x^a y^b (a + b); 0 = degree")},
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_polynomial_regression(s, geom, polynomial_config(o), &ctx);
            }};
}

Method local_polynomial() {
    std::vector<P> ps{integer("order", "Order", 2, 1, 3, "1, 2 or 3")};
    for (auto& a : anisotropy_params()) ps.push_back(std::move(a));
    ps.push_back(search_radius_param());
    ps.push_back(num("radius_minor", "Minor search radius", 0.0, 0.0, kBig, "0 = the search radius"));
    ps.push_back(num("weight_power", "Weight power", 2.0, 1e-9, 100.0, "p in w = (1 - d/R)^p"));
    ps.push_back(max_data_param());
    ps.push_back(boolean("surfer_compatible", "Surfer-compatible", false,
                         "Surfer's local polynomial: least-squares weight (1 - d/R)^(2p) (Surfer applies its weight to "
                         "the residual), only the requested order (blank when it cannot be fitted, no lower-order "
                         "fallback), data on the search ellipse excluded; off = Gridding Studio"));
    return {ids::kGsLocalPolynomial, std::move(ps),
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_local_polynomial(s, geom, local_polynomial_config(o), ctx);
            },
            true};
}

Method triangulation() {
    return {ids::kGsTriangulation, {duplicate_param(1e-9)},
            [](auto s, const auto& geom, const json& o, JobContext& ctx, auto&) {
                return gg::grid_triangulation(s, geom, triangulation_config(o), ctx);
            }};
}

}  // namespace

// ---- configs from resolved options (also used by the tests) -------------------------------------
gs::gridding::IdwConfig idw_config(const nlohmann::json& o) {
    gg::IdwConfig c;
    c.power = d(o, "power");
    c.smooth = d(o, "smoothing");
    c.anisotropy = anisotropy(o);
    c.search_radius = d(o, "search_radius");
    c.max_neighbors = sz(o, "max_data");
    c.surfer_search_boundary = c.xy_tie_break = o.at("surfer_compatible").get<bool>();
    return c;
}
gs::gridding::ShepardConfig shepard_config(const nlohmann::json& o) {
    gg::ShepardConfig c;
    c.nq = sz(o, "nq");
    c.nw = sz(o, "nw");
    c.smoothing = d(o, "smoothing");
    c.duplicate_tolerance = d(o, "duplicate_tolerance");
    if (o.at("surfer_compatible").get<bool>()) c.rq_mode = gg::ShepardRqMode::Surfer;
    return c;
}
gs::gridding::MinCurvatureConfig min_curvature_config(const nlohmann::json& o, const gs::core::GridGeometry& geom) {
    gg::MinCurvatureConfig c;
    c.geom = geom;
    c.internal_tension = d(o, "internal_tension");
    c.boundary_tension = d(o, "boundary_tension");
    c.omega = d(o, "relaxation");
    c.tolerance = d(o, "tolerance");
    c.max_iterations = static_cast<int>(i(o, "max_iterations"));
    c.multi_lattice = o.at("multi_lattice").get<bool>();
    c.relative_tolerance = o.at("relative_tolerance").get<bool>();
    if (o.at("use_outside_data").get<bool>()) c.outside_data = gg::MinCurvatureOutsideData::ExtendGrid;
    c.surfer_compatible = o.at("surfer_compatible").get<bool>();
    return c;
}
gs::gridding::RbfConfig rbf_config(const nlohmann::json& o) {
    gg::RbfConfig c;
    const auto k = o.at("kernel").get<std::string>();
    using K = gg::RbfKernel;
    c.kernel = k == "inverse_multiquadric" ? K::InverseMultiquadric
               : k == "multilog"           ? K::Multilog
               : k == "natural_cubic"      ? K::NaturalCubic
               : k == "thin_plate_spline"  ? K::ThinPlateSpline
                                           : K::Multiquadric;
    c.r_squared = d(o, "r_squared");
    c.auto_r_squared = c.r_squared == 0.0;
    c.anisotropy = anisotropy(o);
    c.merge_duplicates = o.at("merge_duplicates").get<bool>();
    if (o.at("surfer_compatible").get<bool>()) {
        c.polynomial = gg::rbf_surfer_polynomial(c.kernel);
        c.r_squared_rule = gg::RbfRSquaredRule::Surfer;
    }
    return c;
}
gs::gridding::NatNeighConfig natural_neighbour_config(const nlohmann::json& o) {
    gg::NatNeighConfig c;
    c.anisotropy = anisotropy(o);
    c.duplicate_tolerance = d(o, "duplicate_tolerance");
    if (o.at("surfer_compatible").get<bool>()) c.hull_margin_cells = gg::kNatNeighSurferHullMargin;
    return c;
}
gs::gridding::NearestNeighborConfig nearest_neighbour_config(const nlohmann::json& o) {
    gg::NearestNeighborConfig c;
    c.anisotropy = anisotropy(o);
    c.search_radius = d(o, "search_radius");
    c.surfer_search_boundary = c.xy_tie_break = o.at("surfer_compatible").get<bool>();
    return c;
}
gs::gridding::MovingAverageConfig moving_average_config(const nlohmann::json& o) {
    gg::MovingAverageConfig c;
    c.anisotropy = anisotropy(o);
    c.search_radius = d(o, "search_radius");
    c.radius_minor = d(o, "radius_minor");
    c.min_neighbors = sz(o, "min_data");
    c.max_neighbors = sz(o, "max_data");
    c.surfer_search_boundary = o.at("surfer_compatible").get<bool>();
    return c;
}
gs::gridding::PolynomialConfig polynomial_config(const nlohmann::json& o) {
    gg::PolynomialConfig c;
    c.degree = static_cast<int>(i(o, "degree"));
    c.px = static_cast<int>(i(o, "max_x_order"));
    c.py = static_cast<int>(i(o, "max_y_order"));
    c.pt = static_cast<int>(i(o, "max_total_order"));
    return c;
}
gs::gridding::LocalPolynomialConfig local_polynomial_config(const nlohmann::json& o) {
    gg::LocalPolynomialConfig c;
    c.order = static_cast<int>(i(o, "order"));
    c.anisotropy = anisotropy(o);
    c.search_radius = d(o, "search_radius");
    c.radius_minor = d(o, "radius_minor");
    c.weight_power = d(o, "weight_power");
    c.max_neighbors = sz(o, "max_data");
    c.surfer_compatible = c.surfer_search_boundary = o.at("surfer_compatible").get<bool>();
    return c;
}
gs::gridding::TriangConfig triangulation_config(const nlohmann::json& o) {
    gg::TriangConfig c;
    c.duplicate_tolerance = d(o, "duplicate_tolerance");
    return c;
}

std::vector<InterpolatorEntry> interpolators() {
    return {
        {ids::kGsIdw, "Inverse distance to a power (Gridding Studio)"},
        {ids::kGsShepard, "Modified Shepard's method (Gridding Studio)"},
        {ids::kGsMinCurvature, "Minimum curvature (Gridding Studio)"},
        {ids::kGsRbf, "Radial basis function (Gridding Studio)"},
        {ids::kGsNaturalNeighbour, "Natural neighbour (Gridding Studio)"},
        {ids::kGsNearestNeighbour, "Nearest neighbour (Gridding Studio)"},
        {ids::kGsMovingAverage, "Moving average (Gridding Studio)"},
        {ids::kGsPolynomial, "Polynomial regression (Gridding Studio)"},
        {ids::kGsLocalPolynomial, "Local polynomial (Gridding Studio)"},
        {ids::kGsTriangulation, "Triangulation with linear interpolation (Gridding Studio)"},
    };
}

std::unique_ptr<IService> make_gs_interpolator(std::string_view id) {
    for (Method (*f)() : {idw, shepard, min_curvature, rbf, natural_neighbour, nearest_neighbour, moving_average,
                          polynomial, local_polynomial, triangulation}) {
        Method m = f();
        if (m.id == id) return std::make_unique<GsInterpolator>(std::move(m));
    }
    return nullptr;
}

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
