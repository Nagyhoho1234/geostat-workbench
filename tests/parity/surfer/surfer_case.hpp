#pragma once
// Surfer-harness case -> Workbench kriging inputs (validation stream).
// Shared by gw_surfer_driver and test_parity_surfer. Header-only.
//
// Case keys (C:\gridding\surfer-compare README, "Case spec"):
//   grid {cols, rows, xmin, xmax, ymin, ymax}: nodes, Surfer order
//   params.variogram[i] {type, scale, length | slope, power, aniso_ratio, aniso_angle}
//   params.nugget_error, nugget_micro, krig_type point|block, drift none|linear|quadratic
//   params.search {enable, sectors, radius1, radius2, angle, min_data, max_per_sector, max_data}
//   block_rule (top level, Workbench only): "gauss-legendre" (default) | "surfer"
// Mapping (docs/conventions.md): θ CCW from +X -> azimuth 90° − θ; ratio
// (major/minor) -> anis1 = 1/ratio; length = A (formula length); linear with a
// slope S -> sill S, length 1. Search: radius1/radius2 along the axis at θ and
// across it; sectors 1 -> no octant limit, sectors 8 -> max_per_octant
// (gs.kriging2d: 8 sectors; native.krige3d: GSLIB octants, which for 2D data
// degenerate to 4 quadrants, see docs/validation/report.md). Search disabled
// -> unlimited radius, max_data = number of data (global solve).
#include "gw/engines/services.hpp"
#include "gw/model/dataset.hpp"
#include "gw/model/grid.hpp"
#include "gw/model/variogram.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <string>
#include <vector>

namespace gw::validation {

using Pt = std::array<double, 3>;

inline std::vector<Pt> points_of(const nlohmann::json& a) {
    std::vector<Pt> v;
    for (const auto& p : a) v.push_back({p.at(0).get<double>(), p.at(1).get<double>(), p.at(2).get<double>()});
    return v;
}

struct KrigingCase {
    Dataset data;
    VariogramModel model;
    engines::KrigeParams params;
    GridDef def;
};

inline std::string structure_of(const nlohmann::json& c, Structure& s) {
    const std::string t = c.at("type").get<std::string>();
    auto st = structure_type_from_name(t);
    if (!st) return "unknown variogram type " + t;
    s.type = *st;
    if (s.type == StructureType::Linear && c.contains("slope") && !c.contains("scale")) {
        s.sill = c.at("slope").get<double>();
        s.length = 1.0;
    } else {
        s.sill = c.at("scale").get<double>();
        s.length = c.value("length", 1.0);
    }
    s.power = c.value("power", 1.5);
    const double ratio = c.value("aniso_ratio", 1.0);
    const double angle = c.value("aniso_angle", 0.0);
    s.aniso.azimuth = 90.0 - angle;
    s.aniso.anis1 = 1.0 / ratio;
    s.aniso.anis2 = 1.0;
    return {};
}

// Returns "" on success, else the reason.
inline std::string make_kriging_case(const nlohmann::json& req, const std::vector<Pt>& pts, KrigingCase& kc) {
    const auto& p = req.at("params");
    const auto& g = req.at("grid");
    // data: 2D (no Z role)
    Column cx{"X", {}}, cy{"Y", {}}, cv{"Z", {}};
    for (const auto& q : pts) {
        cx.values.push_back(q[0]);
        cy.values.push_back(q[1]);
        cv.values.push_back(q[2]);
    }
    kc.data.name = "case";
    kc.data.columns = {cx, cy, cv};
    kc.data.roles[ColumnRole::X] = {0};
    kc.data.roles[ColumnRole::Y] = {1};
    kc.data.roles[ColumnRole::Variable] = {2};

    kc.model.nugget_error = p.value("nugget_error", 0.0);
    kc.model.nugget_micro = p.value("nugget_micro", 0.0);
    kc.model.vertical_defined = false;
    for (const auto& c : p.at("variogram")) {
        Structure s;
        if (auto why = structure_of(c, s); !why.empty()) return why;
        kc.model.structures.push_back(s);
    }

    const int cols = g.at("cols").get<int>(), rows = g.at("rows").get<int>();
    const double xmin = g.at("xmin").get<double>(), xmax = g.at("xmax").get<double>();
    const double ymin = g.at("ymin").get<double>(), ymax = g.at("ymax").get<double>();
    kc.def.nx = cols;
    kc.def.ny = rows;
    kc.def.nz = 1;
    kc.def.xmn = xmin;
    kc.def.ymn = ymin;
    kc.def.zmn = 0.0;
    kc.def.xsiz = cols > 1 ? (xmax - xmin) / double(cols - 1) : 1.0;
    kc.def.ysiz = rows > 1 ? (ymax - ymin) / double(rows - 1) : 1.0;
    kc.def.zsiz = 1.0;

    auto& kp = kc.params;
    kp.variable = "Z";
    const std::string drift = p.value("drift", "none");
    if (drift == "none") {
        kp.type = engines::KrigeParams::Type::Ordinary;
    } else if (drift == "linear") {
        kp.type = engines::KrigeParams::Type::UniversalDrift;
        kp.drift_terms = {true, true, false, false, false, false, false, false, false};
    } else if (drift == "quadratic") {
        kp.type = engines::KrigeParams::Type::UniversalDrift;
        kp.drift_terms = {true, true, false, true, true, false, true, false, false};
    } else {
        return "unknown drift " + drift;
    }
    if (p.value("krig_type", "point") == "block") {
        const int n = req.value("block_disc", 3);
        kp.block_discretization = {n, n, 1};
        // gs.kriging2d block weights: "surfer" (Surfer's table, findings V-F8) or
        // "gauss-legendre" (Gridding Studio, default)
        const std::string rule = req.value("block_rule", "gauss-legendre");
        if (rule == "surfer") kp.block_rule = engines::KrigeParams::BlockRule::Surfer;
        else if (rule != "gauss-legendre") return "unknown block_rule " + rule;
    }
    const auto search = p.value("search", nlohmann::json::object());
    const int n = static_cast<int>(pts.size());
    if (search.value("enable", false)) {
        const double r1 = search.value("radius1", 1e21), r2 = search.value("radius2", r1);
        kp.search.radii = {r1, r2, std::max(r1, r2)};
        kp.search.angles = {90.0 - search.value("angle", 0.0), 0.0, 0.0};
        kp.search.min_data = search.value("min_data", 1);
        kp.search.max_data = search.value("max_data", n);
        const int sectors = search.value("sectors", 1);
        if (sectors == 8)
            kp.search.max_per_octant = search.value("max_per_sector", kp.search.max_data);
        else if (sectors != 1)
            return "sectors " + std::to_string(sectors) + " cannot be expressed (1 or 8)";
    } else {
        kp.search.radii = {1e21, 1e21, 1e21};
        kp.search.min_data = 1;
        kp.search.max_data = n;
    }
    kp.output_variance = p.value("stddev", true);
    kp.report_stddev = true;
    kp.variance_includes_error_nugget = req.value("variance_includes_error_nugget", true);
    return {};
}

}  // namespace gw::validation
