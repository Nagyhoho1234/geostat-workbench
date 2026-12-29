// gw/gslib/services.hpp — gslib.ik3d (engines::IIndicatorKriger), D46.
//
// ik3d behind the indicator-kriging request. The .par is written here (one
// "nst c0 / it cc ang1 ang2 ang3 / aa_hmax aa_hmin aa_vert" block per cutoff;
// median IK writes the single model at every cutoff and mik = 1). Data are
// staged as every other GSLIB run (gw/gslib/exchange.hpp: origin shift, NaN ->
// 1e30). The request's trimming limits are applied here (values outside become
// missing) and ik3d gets +/-1e21, because ik3d also applies its limits to the
// 0/1 indicators. The output (f8.4, -9.9999 unestimated) is read back as one
// band per cutoff.
#include "gw/gslib/services.hpp"

#include "gw/gslib/exchange.hpp"
#include "gw/model/convention/convert.hpp"
#include "gw/model/geoeas.hpp"
#include "gw/model/number_text.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>

namespace gw::gslib {
namespace {

using engines::IndicatorKrigeParams;
namespace fs = std::filesystem;
namespace conv = gw::convention;

Error bad(const std::string& msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadParams, msg); }
std::string g(double v) { return text::format_number(v, 9); }

}  // namespace

GslibIk3dKriger::GslibIk3dKriger(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<Grid> GslibIk3dKriger::run(const engines::IndicatorKrigeInputs& in, const IndicatorKrigeParams& p,
                                  const GridDef& def, JobContext& ctx) {
    notes_.clear();
    backend_.reset();
    const std::string id(engines::ids::kGslibIk3d);
    if (!in.data) return bad("no dataset");
    if (!in.models) return bad("no indicator model set");
    if (auto v = def.validate(); !v) return v.error();
    const Dataset& src = *in.data;
    const IndicatorModelSet& set = *in.models;
    if (auto v = engines::validate_indicator_models(set); !v) return v.error();
    if (!p.order_relations)
        return not_implemented(id + ": ik3d always corrects order relations (use native.ik3d for raw values)");
    const std::size_t ncut = set.cutoffs.size();
    if (ncut > 50) return bad("ik3d allows at most 50 cutoffs (MAXCUT)");
    if (p.search.max_data > 256) return bad("ik3d: at most 256 data per system (MAXSAM)");
    auto vcol = src.column_index(p.variable);
    if (!vcol) return make_gw_error(ErrorCode::InvalidArgument, kUnknownColumn, "no column '" + p.variable + "'");
    auto role1 = [&](ColumnRole r) -> std::int64_t {
        auto it = src.roles.find(r);
        return it == src.roles.end() || it->second.empty() ? 0 : static_cast<std::int64_t>(it->second.front() + 1);
    };
    if (!role1(ColumnRole::X) || !role1(ColumnRole::Y)) return bad("dataset has no X/Y columns");

    auto gcdf = engines::indicator_global_cdf(src, set, p, &notes_);
    if (!gcdf) return gcdf.error();

    // Models: one GSLIB block per cutoff.
    std::string model_lines;
    for (std::size_t k = 0; k < ncut; ++k) {
        const VariogramModel& m = set.models[set.median_ik ? 0 : k];
        auto gm = conv::to_gslib(m);
        if (!gm) return gm.error();
        if (k == 0 || !set.median_ik)
            for (const auto& n : gm->notes) notes_.push_back(id + ": model " + std::to_string(k + 1) + ": " + n.text);
        std::string block = std::to_string(gm->value.structures.size()) + " " + g(gm->value.c0) + "\n";
        for (const auto& s : gm->value.structures) {
            if (s.it == 3) return bad("ik3d does not allow Gaussian structures (\"Gaussian Model Not Allowed!\")");
            if (s.it == 4) return bad("ik3d needs bounded indicator models (no power structure)");
            block += std::to_string(s.it) + " " + g(s.cc) + " " + g(s.ang1) + " " + g(s.ang2) + " " + g(s.ang3) +
                     "\n" + g(s.aa_hmax) + " " + g(s.aa_hmin) + " " + g(s.aa_vert) + "\n";
        }
        model_lines += block;
    }

    // Data: the request's trimming applied here; rows outside become missing.
    Dataset ds = src;
    {
        auto& vals = ds.columns[*vcol].values;
        std::size_t dropped = 0;
        for (double& v : vals)
            if (std::isfinite(v) && (v < p.tmin || v >= p.tmax)) {
                v = std::numeric_limits<double>::quiet_NaN();
                ++dropped;
            }
        if (dropped) notes_.push_back(id + ": " + std::to_string(dropped) + " data outside the trimming limits left out");
    }

    // Geometry: origin shift, radii.
    const auto shift = exchange::export_shift(ds);
    GridDef sdef = def;
    sdef.xmn -= shift[0];
    sdef.ymn -= shift[1];
    sdef.zmn -= shift[2];
    std::array<double, 3> radii = p.search.radii;
    {
        double ex = def.xsiz * static_cast<double>(def.nx), ey = def.ysiz * static_cast<double>(def.ny),
               ez = def.zsiz * static_cast<double>(def.nz);
        // Data outside the grid widen the extent, so "unlimited" still reaches every datum.
        auto extent = [&](ColumnRole r, double lo, double hi) {
            auto it = ds.roles.find(r);
            if (it == ds.roles.end() || it->second.empty()) return hi - lo;
            for (double v : ds.columns[it->second.front()].values)
                if (std::isfinite(v)) {
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
            return hi - lo;
        };
        ex = extent(ColumnRole::X, def.xmn - 0.5 * def.xsiz, def.xmn + (static_cast<double>(def.nx) - 0.5) * def.xsiz);
        ey = extent(ColumnRole::Y, def.ymn - 0.5 * def.ysiz, def.ymn + (static_cast<double>(def.ny) - 0.5) * def.ysiz);
        ez = extent(ColumnRole::Z, def.zmn - 0.5 * def.zsiz, def.zmn + (static_cast<double>(def.nz) - 0.5) * def.zsiz);
        const double big = std::max(10.0 * std::sqrt(ex * ex + ey * ey + ez * ez), 1.0);
        bool clamped = false;
        for (double& r : radii)
            if (!(r < 1e20)) {
                r = big;
                clamped = true;
            }
        if (clamped) notes_.push_back(id + ": unlimited search radii written as " + g(big) + " (10 x the extent)");
        if (!(radii[0] > 0.0)) return bad("ik3d: the search radius must be > 0");
    }

    const double cutmik = set.cutoffs[(ncut - 1) / 2];
    std::string par = "                  Parameters for IK3D\n                  *******************\n\n"
                      "START OF PARAMETERS:\n1\n0\nnojack.dat\n1 2 0 3\n";
    par += std::to_string(ncut) + "\n";
    for (std::size_t k = 0; k < ncut; ++k) par += (k ? " " : "") + g(set.cutoffs[k]);
    par += "\n";
    for (std::size_t k = 0; k < ncut; ++k) par += (k ? " " : "") + g((*gcdf)[k]);
    par += "\ndata.dat\n" + std::to_string(role1(ColumnRole::X)) + " " + std::to_string(role1(ColumnRole::Y)) + " " +
           std::to_string(role1(ColumnRole::Z)) + " " + std::to_string(*vcol + 1) + "\n";
    par += "nosoft.dat\n1 2 0 3\n" + g(-exchange::kTrimLimit) + " " + g(exchange::kTrimLimit) +
           "\n0\nik3d.dbg\nik3d.out\n";
    par += std::to_string(def.nx) + " " + g(sdef.xmn) + " " + g(def.xsiz) + "\n";
    par += std::to_string(def.ny) + " " + g(sdef.ymn) + " " + g(def.ysiz) + "\n";
    par += std::to_string(def.nz) + " " + g(sdef.zmn) + " " + g(def.zsiz) + "\n";
    par += std::to_string(std::max(p.search.min_data, 0)) + " " + std::to_string(std::max(p.search.max_data, 1)) + "\n";
    par += g(radii[0]) + " " + g(radii[1]) + " " + g(radii[2]) + "\n";
    par += g(p.search.angles[0]) + " " + g(p.search.angles[1]) + " " + g(p.search.angles[2]) + "\n";
    par += std::to_string(std::max(p.search.max_per_octant, 0)) + "\n";
    par += std::string(set.median_ik ? "1 " : "0 ") + g(cutmik) + "\n";
    par += std::string(p.type == IndicatorKrigeParams::Type::Ordinary ? "1" : "0") + "\n";
    par += model_lines;

    // Stage and run.
    const fs::path exe = env_.executable("ik3d");
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
        return make_gw_error(ErrorCode::FileNotFound, kNoExecutable, exe.generic_string() + " not found");
    if (ctx.is_cancelled()) return cancelled_error("ik3d");
    auto dir = make_stage_dir(env_);
    if (!dir) return dir.error();
    struct Cleanup {
        fs::path d;
        bool keep;
        ~Cleanup() {
            std::error_code e;
            if (!keep) fs::remove_all(d, e);
        }
    } cleanup{*dir, env_.keep_stage};
    if (auto w = exchange::write_points(*dir / "data.dat", ds, {}, shift); !w) return w.error();
    {
        std::ofstream out(*dir / "ik3d.par", std::ios::binary | std::ios::trunc);
        out << par;
        if (!out) return make_gw_error(ErrorCode::InvalidArgument, kStageFailed, "cannot write ik3d.par");
    }
    auto op = find_operation(schemas_dir_.empty() ? default_schemas_dir() : schemas_dir_, "ik3d");
    const InvocationMode mode = op ? op->schema.invocation : InvocationMode::Stdin;
    auto outcome = run_process(exe, mode, "ik3d.par", *dir, env_, ctx);
    if (!outcome) return outcome.error();
    engines::BackendRun br;
    br.program = "ik3d";
    br.backend_version = env_.version_string();
    br.par_text = par;
    br.exit_code = outcome->exit_code;
    const std::size_t tail = std::min<std::size_t>(outcome->console.size(), 20);
    br.console_tail.assign(outcome->console.end() - static_cast<std::ptrdiff_t>(tail), outcome->console.end());
    backend_ = br;
    if (outcome->cancelled) return cancelled_error("ik3d");
    if (!outcome->start_error.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.start_failed",
                             "ik3d failed to start: " + outcome->start_error);
    geoeas::ReadOptions ro;
    ro.unest = {-9.9999};
    auto t = geoeas::read(*dir / "ik3d.out", ro);
    if (!t || t->columns.size() != ncut || static_cast<std::int64_t>(t->rows()) != def.cell_count()) {
        std::string msg = "ik3d wrote no complete output";
        if (!outcome->console.empty()) msg += " (console: " + outcome->console.back() + ")";
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.run_failed", msg);
    }
    Grid out;
    out.def = def;
    for (std::size_t k = 0; k < ncut; ++k) {
        const std::string name = engines::indicator_band_name(set.cutoffs[k]);
        out.band_names.push_back(name);
        out.band_notes[name] = "P(Z <= " + g(set.cutoffs[k]) + ")";
        out.bands.push_back(std::move(t->columns[k]));
    }
    if (set.median_ik) notes_.push_back(id + ": median IK (mik = 1), the model written at every cutoff");
    notes_.push_back(id + ": probabilities as ik3d prints them (4 decimals), order relations corrected by ik3d");
    return out;
}

}  // namespace gw::gslib
