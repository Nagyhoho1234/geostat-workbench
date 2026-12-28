// gw/gslib/services.hpp — gslib.cokb3d (engines::ICokriger), leftovers round item 3.
//
// cokb3d behind the cokriging request. The .par is written here: the Toolbox
// schema (schemas/gslib/cokb3d.json) models only the Markov model 2 branch of
// the parameter file, while the request needs the LMC branch (imodel 3, one
// "i j / nst c0 / structures" block per member) and Markov model 1. Inputs are
// staged like every other GSLIB run (gw/gslib/exchange.hpp: automatic origin
// shift, NaN -> 1e30 trimmed by +/-1e21); a collocated secondary grid is
// written as a GeoEAS grid file (secfl, one column, GSLIB order).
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

using engines::CokrigeParams;
namespace fs = std::filesystem;
namespace conv = gw::convention;

Error bad(const std::string& msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadParams, msg); }
std::string g(double v) { return text::format_number(v, 9); }

// GSLIB lines of one member; cross members may have negative sills and nuggets:
// converted with absolute values (the conversion is linear in the sills), signs restored.
Result<std::string> member_lines(const VariogramModel& m, int i, int j, std::vector<std::string>& notes) {
    VariogramModel a = m;
    a.nugget_micro = std::abs(a.nugget_micro);
    a.nugget_error = std::abs(a.nugget_error);
    for (auto& s : a.structures) s.sill = std::abs(s.sill);
    // Zero-sill structures (from the LMC matrices) are dropped: GSLIB needs none.
    std::vector<double> sign;
    VariogramModel b = a;
    b.structures.clear();
    for (std::size_t k = 0; k < m.structures.size(); ++k)
        if (m.structures[k].sill != 0.0) {
            b.structures.push_back(a.structures[k]);
            sign.push_back(m.structures[k].sill < 0.0 ? -1.0 : 1.0);
        }
    auto gm = conv::to_gslib(b);
    if (!gm) return gm.error();
    for (const auto& n : gm->notes) notes.push_back("cokb3d: member " + std::to_string(i) + "," + std::to_string(j) +
                                                    ": " + n.text);
    const double c0sign = (m.nugget_micro + m.nugget_error) < 0.0 ? -1.0 : 1.0;
    std::string out = std::to_string(i) + " " + std::to_string(j) + "\n" +
                      std::to_string(gm->value.structures.size()) + " " + g(c0sign * gm->value.c0) + "\n";
    if (gm->value.structures.size() > 4) return bad("cokb3d allows at most 4 structures per member");
    for (std::size_t k = 0; k < gm->value.structures.size(); ++k) {
        const auto& s = gm->value.structures[k];
        out += std::to_string(s.it) + " " + g(sign[k] * s.cc) + " " + g(s.ang1) + " " + g(s.ang2) + " " + g(s.ang3) +
               "\n" + g(s.aa_hmax) + " " + g(s.aa_hmin) + " " + g(s.aa_vert) + "\n";
    }
    return out;
}

double mean_of(const std::vector<double>& v, double tmin, double tmax) {
    double s = 0.0;
    std::size_t n = 0;
    for (double x : v)
        if (std::isfinite(x) && x >= tmin && x < tmax) {
            s += x;
            ++n;
        }
    return n ? s / static_cast<double>(n) : 0.0;
}

}  // namespace

GslibCokb3dCokriger::GslibCokb3dCokriger(GslibEnvironment env, fs::path schemas_dir)
    : env_(std::move(env)), schemas_dir_(std::move(schemas_dir)) {}

Result<Grid> GslibCokb3dCokriger::run(const engines::CokrigeInputs& in, const CokrigeParams& p, const GridDef& def,
                                      JobContext& ctx) {
    notes_.clear();
    backend_.reset();
    const std::string id(engines::ids::kGslibCokb3d);
    if (!in.data) return bad("no dataset");
    const Dataset& ds = *in.data;
    const bool coloc = p.mode == CokrigeParams::Mode::Collocated;
    if (coloc && p.type == CokrigeParams::Type::OrdinaryTraditional)
        return bad("cokb3d: collocated cokriging needs simple or standardized ordinary cokriging");
    if (!coloc && p.model == CokrigeParams::Model::MarkovModel1)
        return bad("cokb3d: Markov model 1 is for collocated cokriging");
    if (!coloc && (p.secondaries.empty() || p.secondaries.size() > 2))
        return not_implemented(id + ": full cokriging with " + std::to_string(p.secondaries.size()) +
                               " secondary variables (cokb3d: 1 or 2, MAXVAR = 3)");
    if (p.search.max_data > 256 || p.max_secondary > 256) return bad("cokb3d: at most 256 data per variable (MAXSAM)");
    const int nvr = coloc ? 1 : 1 + static_cast<int>(p.secondaries.size());
    std::vector<std::string> names{p.primary};
    if (!coloc) names.insert(names.end(), p.secondaries.begin(), p.secondaries.end());
    std::vector<std::int64_t> cols;
    for (const auto& n : names) {
        auto c = ds.column_index(n);
        if (!c) return make_gw_error(ErrorCode::InvalidArgument, kUnknownColumn, "no column '" + n + "'");
        cols.push_back(static_cast<std::int64_t>(*c + 1));
    }
    auto role1 = [&](ColumnRole r) -> std::int64_t {
        auto it = ds.roles.find(r);
        return it == ds.roles.end() || it->second.empty() ? 0 : static_cast<std::int64_t>(it->second.front() + 1);
    };
    if (!role1(ColumnRole::X) || !role1(ColumnRole::Y)) return bad("dataset has no X/Y columns");

    // Secondary grid (collocated).
    const std::vector<double>* sband = nullptr;
    if (coloc) {
        if (!in.secondary_grid) return bad("collocated cokriging needs a secondary grid");
        sband = in.secondary_grid->band("secondary");
        if (!sband && !in.secondary_grid->bands.empty()) sband = &in.secondary_grid->bands.front();
        const GridDef& sg = in.secondary_grid->def;
        if (!sband || sg.nx != def.nx || sg.ny != def.ny || sg.nz != def.nz)
            return bad("the secondary grid must be on the target grid definition");
    }

    // Model.
    const double tmin = std::max(p.tmin, -exchange::kTrimLimit), tmax = std::min(p.tmax, exchange::kTrimLimit);
    std::string model_lines;
    int imodel = 3;
    double var2 = p.secondary_variance;
    if (p.model == CokrigeParams::Model::Lmc) {
        if (!in.lmc) return bad("no coregionalization model");
        if (auto v = in.lmc->validate(); !v) return v.error();
        const std::size_t n = coloc ? 2 : static_cast<std::size_t>(nvr);
        if (in.lmc->size() != n)
            return bad("the coregionalization model has " + std::to_string(in.lmc->size()) + " variables, cokb3d " +
                       std::to_string(n));
        // Same variable matching as native.cokrige3d: by name, else by position.
        std::vector<std::size_t> map(n);
        std::vector<std::string> want = names;
        if (coloc) want.push_back("secondary");
        bool by_name = true;
        for (std::size_t i = 0; i < n && by_name; ++i) {
            auto it = std::find(in.lmc->variables.begin(), in.lmc->variables.end(), want[i]);
            by_name = it != in.lmc->variables.end();
            if (by_name) map[i] = static_cast<std::size_t>(it - in.lmc->variables.begin());
        }
        if (!by_name)
            for (std::size_t i = 0; i < n; ++i) map[i] = i;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i; j < n; ++j) {
                const VariogramModel* m = in.lmc->member(map[i], map[j]);
                if (!m) return bad("coregionalization member missing");
                auto t = member_lines(*m, static_cast<int>(i + 1), static_cast<int>(j + 1), notes_);
                if (!t) return t.error();
                model_lines += *t;
            }
        // cokb3d's own check of an LMC (all members with the same structures): every
        // direct nugget and sill > 0 and c_ii·c_jj >= c_ij² in single precision. When
        // it fails cokb3d asks "proceed? (y/n)" on the console and dies on the closed
        // stdin, so the request is refused here with the reason.
        {
            auto nonzero = [](const VariogramModel& m) {
                std::vector<double> v;
                for (const auto& st : m.structures)
                    if (st.sill != 0.0) v.push_back(st.sill);
                return v;
            };
            bool same = true;
            const std::size_t nst0 = nonzero(*in.lmc->member(map[0], map[0])).size();
            for (std::size_t i = 0; i < n; ++i)
                for (std::size_t j = 0; j < n; ++j) same = same && nonzero(*in.lmc->member(map[i], map[j])).size() == nst0;
            if (same)
                for (std::size_t i = 0; i < n; ++i)
                    for (std::size_t j = i + 1; j < n; ++j) {
                        const VariogramModel &a = *in.lmc->member(map[i], map[i]), &b = *in.lmc->member(map[j], map[j]),
                                             &c = *in.lmc->member(map[i], map[j]);
                        auto f = [](double v) { return static_cast<float>(v); };
                        auto fails = [&](double aii, double bjj, double cij) {
                            return f(aii) <= 0.0f || f(bjj) <= 0.0f || f(aii) * f(bjj) < f(cij) * f(cij);
                        };
                        std::string what;
                        if (fails(a.nugget_micro + a.nugget_error, b.nugget_micro + b.nugget_error,
                                  c.nugget_micro + c.nugget_error))
                            what = "the nugget effects";
                        const auto sa = nonzero(a), sb = nonzero(b), sc = nonzero(c);
                        for (std::size_t k = 0; k < sa.size() && what.empty(); ++k)
                            if (fails(sa[k], sb[k], sc[k])) what = "structure " + std::to_string(k + 1);
                        if (!what.empty())
                            return make_gw_error(
                                ErrorCode::InvalidArgument, "gw.gslib.cokb3d_not_posdef",
                                "cokb3d refuses this coregionalization model: " + what + " of variables " +
                                    std::to_string(i + 1) + " and " + std::to_string(j + 1) +
                                    " fail its check (direct nugget and sills must be > 0 and c_ii*c_jj >= c_ij^2 in "
                                    "single precision; a zero nugget or a rank-1 matrix fails). The model is PSD; "
                                    "native.cokrige3d accepts it.");
                    }
        }
    } else {
        imodel = 1;
        if (!in.primary_model) return bad("Markov model 1 needs the primary variogram model");
        auto t = member_lines(*in.primary_model, 1, 1, notes_);
        if (!t) return t.error();
        model_lines = *t;
        if (!(var2 > 0.0)) {
            const double m = mean_of(*sband, tmin, tmax);
            double s = 0.0;
            std::size_t k = 0;
            for (double x : *sband)
                if (std::isfinite(x)) {
                    s += (x - m) * (x - m);
                    ++k;
                }
            var2 = k ? s / static_cast<double>(k) : 0.0;
            notes_.push_back(id + ": Markov model 1 secondary variance from the grid = " + text::format_number(var2, 6));
        }
    }

    // Means.
    std::vector<double> means = p.means;
    const std::size_t nmeans = coloc ? 2 : static_cast<std::size_t>(nvr);
    if (means.empty()) {
        for (std::size_t k = 0; k < nmeans; ++k) {
            if (coloc && k == 1)
                means.push_back(mean_of(*sband, tmin, tmax));
            else
                means.push_back(mean_of(ds.column(names[k])->values, tmin, tmax));
        }
        if (p.type != CokrigeParams::Type::OrdinaryTraditional)
            notes_.push_back(id + ": means from the data (naive, not declustered)");
    }
    if (means.size() != nmeans) return bad("give one mean per variable, or none");

    // Geometry: origin shift, radii.
    const auto shift = exchange::export_shift(ds);
    GridDef sdef = def;
    sdef.xmn -= shift[0];
    sdef.ymn -= shift[1];
    sdef.zmn -= shift[2];
    std::array<double, 3> radii = p.search.radii;
    {
        const double ex = def.xsiz * static_cast<double>(def.nx), ey = def.ysiz * static_cast<double>(def.ny),
                     ez = def.zsiz * static_cast<double>(def.nz);
        const double big = std::max(10.0 * std::sqrt(ex * ex + ey * ey + ez * ez), 1.0);
        bool clamped = false;
        for (double& r : radii)
            if (!(r < 1e20)) {
                r = big;
                clamped = true;
            }
        if (clamped) notes_.push_back(id + ": unlimited search radii written as " + g(big) + " (10 x the grid extent)");
    }
    if (p.search.max_per_octant > 0) notes_.push_back(id + ": max per octant is not used by cokb3d");
    notes_.push_back(id + ": cokb3d searches with the primary radii only");

    const int ktype = p.type == CokrigeParams::Type::Simple ? 0 : (p.type == CokrigeParams::Type::OrdinaryStandardized ? 1 : 2);
    std::string par = "                  Parameters for COKB3D\n                  *********************\n\n"
                      "START OF PARAMETERS:\ndata.dat\n";
    par += std::to_string(nvr) + "\n" + std::to_string(role1(ColumnRole::X)) + " " +
           std::to_string(role1(ColumnRole::Y)) + " " + std::to_string(role1(ColumnRole::Z));
    for (auto c : cols) par += " " + std::to_string(c);
    par += "\n" + g(tmin) + " " + g(tmax) + "\n" + std::string(coloc ? "1" : "0") + "\nsec.dat\n1\n0\nnolvm.dat\n1\n0\n"
           "cokb3d.dbg\ncokb3d.out\n";
    par += std::to_string(def.nx) + " " + g(sdef.xmn) + " " + g(def.xsiz) + "\n";
    par += std::to_string(def.ny) + " " + g(sdef.ymn) + " " + g(def.ysiz) + "\n";
    par += std::to_string(def.nz) + " " + g(sdef.zmn) + " " + g(def.zsiz) + "\n";
    par += std::to_string(std::max(1, p.block_discretization[0])) + " " +
           std::to_string(std::max(1, p.block_discretization[1])) + " " +
           std::to_string(std::max(1, p.block_discretization[2])) + "\n";
    par += std::to_string(std::max(p.search.min_data, 0)) + " " + std::to_string(std::max(p.search.max_data, 1)) + " " +
           std::to_string(coloc ? 1 : std::max(p.max_secondary, 0)) + "\n";
    const std::string rl = g(radii[0]) + " " + g(radii[1]) + " " + g(radii[2]) + "\n";
    par += rl + rl;
    par += g(p.search.angles[0]) + " " + g(p.search.angles[1]) + " " + g(p.search.angles[2]) + "\n";
    par += std::to_string(ktype) + "\n";
    for (std::size_t k = 0; k < means.size(); ++k) par += (k ? " " : "") + g(means[k]);
    par += "\n" + std::to_string(imodel) + "\n" + g(p.correlation) + "\n" + g(var2 > 0.0 ? var2 : 1.0) + "\n1\n";
    par += model_lines;

    // Stage and run.
    const fs::path exe = env_.executable("cokb3d");
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec))
        return make_gw_error(ErrorCode::FileNotFound, kNoExecutable, exe.generic_string() + " not found");
    if (ctx.is_cancelled()) return cancelled_error("cokb3d");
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
    std::size_t nosec = 0;
    if (coloc) {
        Grid sg;
        sg.def = def;
        sg.band_names = {"secondary"};
        sg.bands = {*sband};
        for (double v : *sband) nosec += std::isfinite(v) ? 0u : 1u;
        if (auto w = geoeas::write_grid(*dir / "sec.dat", sg); !w) return w.error();
    }
    {
        std::ofstream out(*dir / "cokb3d.par", std::ios::binary | std::ios::trunc);
        out << par;
        if (!out) return make_gw_error(ErrorCode::InvalidArgument, kStageFailed, "cannot write cokb3d.par");
    }
    auto op = find_operation(schemas_dir_.empty() ? default_schemas_dir() : schemas_dir_, "cokb3d");
    const InvocationMode mode = op ? op->schema.invocation : InvocationMode::Stdin;
    auto outcome = run_process(exe, mode, "cokb3d.par", *dir, env_, ctx);
    if (!outcome) return outcome.error();
    engines::BackendRun br;
    br.program = "cokb3d";
    br.backend_version = env_.version_string();
    br.par_text = par;
    br.exit_code = outcome->exit_code;
    const std::size_t tail = std::min<std::size_t>(outcome->console.size(), 20);
    br.console_tail.assign(outcome->console.end() - static_cast<std::ptrdiff_t>(tail), outcome->console.end());
    backend_ = br;
    if (outcome->cancelled) return cancelled_error("cokb3d");
    if (!outcome->start_error.empty())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.start_failed", "cokb3d failed to start: " + outcome->start_error);
    geoeas::ReadOptions ro;
    ro.unest = {-999.0};
    auto t = geoeas::read(*dir / "cokb3d.out", ro);
    if (!t || t->columns.size() < 2 || static_cast<std::int64_t>(t->rows()) != def.cell_count()) {
        std::string msg = "cokb3d wrote no complete output";
        if (!outcome->console.empty()) msg += " (console: " + outcome->console.back() + ")";
        return make_gw_error(ErrorCode::InvalidArgument, "gw.gslib.run_failed", msg);
    }
    Grid out;
    out.def = def;
    out.band_names = {"estimate"};
    out.bands = {t->columns[0]};
    if (coloc && nosec) {
        for (std::size_t i = 0; i < sband->size(); ++i)
            if (!std::isfinite((*sband)[i])) out.bands[0][i] = t->columns[1][i] = std::numeric_limits<double>::quiet_NaN();
        notes_.push_back(id + ": " + std::to_string(nosec) + " nodes without a secondary value set to no data");
    }
    if (p.output_variance) {
        std::vector<double> v = t->columns[1];
        if (p.report_stddev)
            for (double& x : v)
                if (std::isfinite(x)) x = std::sqrt(std::max(x, 0.0));
        out.band_names.push_back(p.report_stddev ? "stddev" : "variance");
        out.bands.push_back(std::move(v));
    }
    notes_.push_back(id + ": variance as cokb3d computes it (the ordinary-cokriging Lagrange multipliers are "
                          "subtracted unscaled; native.cokrige3d scales them by C11(0))");
    return out;
}

}  // namespace gw::gslib
