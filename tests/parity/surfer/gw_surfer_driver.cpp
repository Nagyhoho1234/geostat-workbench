// gw_surfer_driver — runs one Surfer-harness case through the Workbench and
// writes the grids as JSON (validation stream, docs/validation/).
//
//   gw_surfer_driver <request.json> <response.json>
//
// The request is a case of C:\gridding\surfer-compare (cases/*.json, see its
// README) flattened by tools/validation/three_way.py, plus
//   "engine": "gs.kriging2d" | "native.krige3d"   (Workbench estimators)
//           | "gs.rbf" | "gs.mincurv" | "gs.natneigh"   (copied gs_gridding, no
//             Workbench service yet: called directly, the code the Workbench ships)
//   "points": [[x, y, z], ...]
//   "variance_includes_error_nugget": bool (default true = Workbench default)
//   "block_disc": int (native.krige3d block discretisation per axis, default 3)
//   "block_rule": "gauss-legendre" (default) | "surfer" (gs.kriging2d block weights)
// The response holds "estimate" and (kriging) "stddev" in Surfer order
// (row 0 = ymin, col 0 = xmin), null = no data, plus "notes" and "seconds".
//
// The model is built from the case with the documented conventions
// (docs/conventions.md §2, §3): Surfer/GS angle θ (CCW from +X) ->
// azimuth = 90° − θ, ratio = major/minor -> anis1 = 1/ratio, length = A.
#include "surfer_case.hpp"

#include "gw/estim/krige3d.hpp"

#include "grid_mincurv.hpp"
#include "grid_natneigh.hpp"
#include "grid_rbf.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>

using nlohmann::json;
using namespace gw;

namespace {

json grid_json(const std::vector<double>& v) {
    json a = json::array();
    for (double d : v) a.push_back(std::isfinite(d) ? json(d) : json(nullptr));
    return a;
}

std::vector<double> from_gs(const gs::core::Grid2D& g) {
    std::vector<double> v(g.z.size());
    for (std::size_t i = 0; i < v.size(); ++i)
        v[i] = (g.z[i] == gs::core::kNoDataValue || !std::isfinite(g.z[i])) ? std::nan("") : g.z[i];
    return v;
}

gs::core::GridGeometry geom_of(const json& g) {
    gs::core::GridGeometry geom;
    geom.cols = g.at("cols").get<std::uint64_t>();
    geom.rows = g.at("rows").get<std::uint64_t>();
    geom.xmin = g.at("xmin").get<double>();
    geom.xmax = g.at("xmax").get<double>();
    geom.ymin = g.at("ymin").get<double>();
    geom.ymax = g.at("ymax").get<double>();
    return geom;
}

int fail(const std::string& what) {
    std::cerr << "gw_surfer_driver: " << what << "\n";
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) return fail("usage: gw_surfer_driver <request.json> <response.json>");
    json req;
    try {
        std::ifstream in(argv[1]);
        req = json::parse(in);
    } catch (const std::exception& e) {
        return fail(std::string("bad request: ") + e.what());
    }
    const std::string engine = req.value("engine", "gs.kriging2d");
    const auto pts = gw::validation::points_of(req.at("points"));
    const json& params = req.value("params", json::object());
    json resp;
    resp["engine"] = engine;
    const auto t0 = std::chrono::steady_clock::now();
    JobContext ctx;
    std::vector<std::string> notes;

    if (engine == "gs.kriging2d" || engine == "native.krige3d") {
        gw::validation::KrigingCase kc;
        auto made = gw::validation::make_kriging_case(req, pts, kc);
        if (!made.empty()) return fail(made);
        Result<Grid> g = Grid{};
        if (engine == "gs.kriging2d") {
            engines::ServiceRegistry reg;
            engines::register_engine_services(reg);
            auto est = reg.create<engines::IEstimator>(engines::ids::kGsKriging);
            if (!est) return fail("gs.kriging2d not registered");
            g = est->run(kc.data, kc.model, kc.params, kc.def, ctx);
            notes = est->run_notes();
        } else {
            g = estim::krige3d(kc.data, kc.model, kc.params, kc.def, ctx, {}, &notes);
        }
        if (!g) return fail("kriging failed: " + g.error().message + " " + g.error().detail);
        resp["estimate"] = grid_json(*g->band("estimate"));
        if (const auto* sd = g->band("stddev")) resp["stddev"] = grid_json(*sd);
    } else {
        std::vector<gs::gridding::PipelinePoint> pp;
        for (const auto& p : pts) pp.push_back({p[0], p[1], p[2]});
        const auto geom = geom_of(req.at("grid"));
        if (engine == "gs.rbf") {
            gs::gridding::RbfConfig cfg;
            const std::string k = params.value("kernel", "mq");
            if (!gs::gridding::rbf_kernel_from_name(k, cfg.kernel)) return fail("unknown rbf kernel " + k);
            if (params.contains("r2")) {
                cfg.auto_r_squared = false;
                cfg.r_squared = params.at("r2").get<double>();
            }
            auto model = gs::gridding::fit_rbf(pp, cfg, &ctx);
            if (!model) return fail("rbf fit failed: " + model.error().message);
            resp["r_squared_used"] = model->r_squared;
            auto g = gs::gridding::evaluate_rbf_grid(*model, geom, &ctx);
            if (!g) return fail("rbf failed: " + g.error().message);
            resp["estimate"] = grid_json(from_gs(*g));
        } else if (engine == "gs.mincurv") {
            gs::gridding::MinCurvatureConfig cfg;
            cfg.geom = geom;
            cfg.internal_tension = params.value("internal_tension", 0.0);
            cfg.boundary_tension = params.value("boundary_tension", 0.0);
            cfg.omega = params.value("gs_omega", 1.5);
            cfg.tolerance = params.value("gs_tolerance", 1e-5);
            cfg.max_iterations = params.value("gs_max_iterations", 5000);
            cfg.threads = 1;
            auto r = gs::gridding::grid_minimum_curvature(pp, cfg, ctx);
            if (!r) return fail("mincurv failed: " + r.error().message);
            resp["estimate"] = grid_json(from_gs(r->grid));
            resp["iterations"] = r->iterations;
            resp["converged"] = r->converged;
            resp["final_delta"] = r->final_delta;
        } else if (engine == "gs.natneigh") {
            gs::gridding::NatNeighConfig cfg;
            auto g = gs::gridding::grid_natural_neighbor(pp, geom, cfg, ctx);
            if (!g) return fail("natural neighbour failed: " + g.error().message);
            resp["estimate"] = grid_json(from_gs(*g));
        } else {
            return fail("unknown engine " + engine);
        }
    }
    resp["seconds"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    resp["notes"] = notes;
    std::ofstream out(argv[2]);
    out << resp.dump();
    return out ? 0 : fail("cannot write response");
}
