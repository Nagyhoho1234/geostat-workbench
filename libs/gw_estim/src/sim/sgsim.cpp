// native.sgsim — sequential Gaussian simulation on a 3D grid (WS11).
// Written from the method (Deutsch & Journel 1998, §V.2.3; Goovaerts 1997,
// §8.2); no GSLIB code is translated. See gw/estim/sim.hpp.
#include "sim_common.hpp"

#include "gw/engines/search.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>

namespace gw::estim {

namespace {

using engines::KrigeParams;
using engines::SimInputs;
using engines::SimParams;


}  // namespace

Result<GridStack> sgsim(const SimInputs& in, const SimParams& p, const GridDef& def,
                        const std::filesystem::path& storage, JobContext& ctx, const SgsimOptions& opt_in,
                        std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    const SgsimOptions opt = effective_options(opt_in, p);   // contracts-v4: SimParams fields win
    const auto bad = [](std::string m) { return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, std::move(m)); };
    if (!in.data) return bad("sgsim: no conditioning dataset");
    if (!in.model) return make_gw_error(ErrorCode::InvalidArgument, kSimNoModel, "sgsim: no variogram model");
    if (auto v = def.validate(); !v) return v.error();
    if (p.realizations < 1) return bad("sgsim: realizations must be >= 1");
    const KrigeParams& kp = p.kriging;
    if (kp.type != KrigeParams::Type::Simple && kp.type != KrigeParams::Type::Ordinary)
        return not_implemented("sgsim with kriging types other than simple and ordinary");
    if (kp.block_discretization != std::array<int, 3>{1, 1, 1})
        notes.push_back("sgsim: block discretisation ignored (point simulation)");
    if (kp.search.max_data < 1) return bad("sgsim: search.max_data must be >= 1");

    // ---- data and normal scores ----
    auto samples = sim::extract_samples(*in.data, kp.variable, kp.tmin, kp.tmax, opt.weight_set, def.zmn);
    if (!samples) return samples.error();
    sim::Samples& s = *samples;

    std::optional<TransformTable> table;   // back-transform table
    bool forward = false;
    if (in.transform) {
        if (in.transform->table.empty()) return bad("sgsim: the transform table is empty");
        table = *in.transform;
        forward = in.transform->source_variable.empty() || in.transform->source_variable == kp.variable;
        if (!forward)
            notes.push_back("sgsim: column '" + kp.variable + "' taken as normal scores; the table of '" +
                            in.transform->source_variable + "' only back-transforms");
    } else if (p.back_transform) {
        if (s.v.empty()) return bad("sgsim: no data to build a normal-score table from");
        auto t = normal_score_table(s.v, s.w);
        if (!t) return t.error();
        t->source_variable = kp.variable;
        t->weight_set = opt.weight_set;
        t->lower = opt.lower;
        t->upper = opt.upper;
        if (opt.zmin) t->zmin = std::min(*opt.zmin, t->zmin);
        if (opt.zmax) t->zmax = std::max(*opt.zmax, t->zmax);
        table = std::move(*t);
        forward = true;
        notes.push_back("sgsim: normal-score table built from the " + std::to_string(s.v.size()) +
                        " data (no session transform table given)");
    }
    if (table && p.back_transform) {
        // Tail parameters (N-27): the power tails use 1/param and the hyperbolic tail
        // pow(z_last, param); a zero, negative or non-finite value gives NaN or Inf values.
        const auto good = [](double w) { return std::isfinite(w) && w > 0.0; };
        if (table->lower.option == 2 && !good(table->lower.param))
            return bad("sgsim: the power lower tail needs a positive, finite parameter");
        if ((table->upper.option == 2 || table->upper.option == 4) && !good(table->upper.param))
            return bad("sgsim: the power/hyperbolic upper tail needs a positive, finite parameter");
        if (table->upper.option == 4 && !table->table.empty() && !(table->table.back().first > 0.0))
            return bad("sgsim: the hyperbolic upper tail needs a positive largest table value");
        if (std::isnan(table->zmin) || std::isnan(table->zmax)) return bad("sgsim: zmin and zmax must be numbers");
    }
    const bool gaussian = table.has_value();   // simulation in normal-score space
    const bool back = gaussian && p.back_transform;
    std::vector<double> yv(s.v.size());
    for (std::size_t i = 0; i < s.v.size(); ++i) yv[i] = forward ? forward_transform(*table, s.v[i]) : s.v[i];

    // ---- model ----
    // Fix round B (UI H5): the Project's sill policy and "fold error nugget"
    // (SimParams::sill_policy, KrigeParams::fold_error_nugget) are applied
    // exactly as gslib.sgsim / the sgsim form apply them, so both engines
    // refuse, rescale or accept the same model. The sill policy applies in
    // normal-score space only (raw-value simulation keeps the model's sills).
    std::vector<std::string> policy_notes;
    auto policed = engines::apply_normal_score_policy(*in.model, gaussian ? p.sill_policy : SillPolicy::AsIs,
                                                      kp.fold_error_nugget, policy_notes);
    if (!policed) {
        Error e = policed.error();
        e.message = "sgsim: " + e.message;
        return e;
    }
    for (auto& n : policy_notes)
        if (gaussian || n.rfind("warning: total sill", 0) != 0) notes.push_back("sgsim: " + n);
    auto cov = CovarianceModel::create(*policed);
    if (!cov) return cov.error();
    if (!cov->bounded()) return bad("sgsim: the variogram model must have a sill (bounded structures only)");
    const bool ordinary = kp.type == KrigeParams::Type::Ordinary;
    const double mean = gaussian ? 0.0 : (ordinary ? 0.0 : kp.simple_mean);
    double ok_fallback_mean = mean;
    if (ordinary && !gaussian && !yv.empty()) {
        double sw = 0.0, sv = 0.0;
        for (std::size_t i = 0; i < yv.size(); ++i) {
            sw += s.w[i];
            sv += s.w[i] * yv[i];
        }
        ok_fallback_mean = sw > 0.0 ? sv / sw : 0.0;
    }
    const double sk_mean = ordinary ? ok_fallback_mean : mean;

    // ---- geometry ----
    const sim::NodeGrid g = sim::make_node_grid(def);
    const sim::Assignment asg = sim::assign_data(g, s, p.assign_data_to_nodes);
    if (asg.dropped > 0)
        notes.push_back("sgsim: " + std::to_string(asg.dropped) +
                        " data share a node with a closer datum and are not used");
    if (p.assign_data_to_nodes && !asg.free_data.empty())
        notes.push_back("sgsim: " + std::to_string(asg.free_data.size()) +
                        " data outside the grid are searched as data");
    auto tmpl = sim::build_template(g, kp.search, std::max<std::size_t>(opt.max_template, 1));
    if (!tmpl) return tmpl.error();
    if (tmpl->truncated)
        notes.push_back("sgsim: node search template limited to the " + std::to_string(tmpl->off.size()) +
                        " nearest offsets");
    std::vector<double> fx, fy, fz;
    for (std::size_t d : asg.free_data) {
        fx.push_back(s.x[d]);
        fy.push_back(s.y[d]);
        fz.push_back(s.z[d]);
    }
    auto fsearch = NeighborSearch::create(fx, fy, fz, kp.search);
    if (!fsearch) return fsearch.error();
    sim::Neighbourhood::Config nc;
    nc.max_data = kp.search.max_data;
    nc.max_nodes = opt.max_previous_nodes < 0 ? kp.search.max_data : opt.max_previous_nodes;
    nc.min_data = kp.search.min_data;
    const sim::Neighbourhood hood(g, s, asg, *tmpl, &*fsearch, asg.free_data, nc);
    const auto levels = sim::path_levels(g, asg, p.multiple_grid_levels);

    auto stack = GridStack::create(def, p.realizations, storage);
    if (!stack) return stack.error();
    std::mutex write_mutex;
    const auto n = static_cast<std::size_t>(g.n);
    const std::uint64_t seed = static_cast<std::uint64_t>(p.seed);

    auto res = sim::run_realizations(
        p.realizations, ctx, "sgsim",
        [&](std::int64_t r, std::size_t, const std::function<void(double)>& progress) -> Result<void> {
            sim::Rng rng(seed, static_cast<std::uint64_t>(r));
            std::vector<double> val(n, sim::kNaN);
            std::vector<char> known(n, 0);
            for (std::size_t node = 0; node < n; ++node) {
                const std::int64_t d = asg.node_datum[node];
                if (d >= 0) {
                    val[node] = yv[static_cast<std::size_t>(d)];
                    known[node] = 1;
                }
            }
            std::vector<std::int64_t> path;
            sim::draw_path(levels, rng, path);
            std::vector<sim::Neigh> nb;
            NeighborSearch::Scratch scratch;
            std::vector<Neighbor> tmp;
            sim::KrigeWork wk;
            for (std::size_t k = 0; k < path.size(); ++k) {
                if ((k & 255u) == 0) {
                    if (ctx.is_cancelled()) return gs::core::make_error(ErrorCode::Cancelled, "cancelled");
                    progress(static_cast<double>(k) / static_cast<double>(path.size()));
                }
                const std::int64_t node = path[k];
                std::int64_t ix, iy, iz;
                g.coords(node, ix, iy, iz);
                const double x0 = g.xc(ix), y0 = g.yc(iy), z0 = g.zc(iz);
                hood.gather(node, known, nb, scratch, tmp);
                double m = sk_mean, var = cov->c0();
                if (!nb.empty() && static_cast<int>(nb.size()) >= nc.min_data) {
                    bool use_ok = ordinary;
                    for (;;) {
                        double kv = 0.0;
                        if (sim::krige(*cov, nb, x0, y0, z0, use_ok, wk, kv)) {
                            double est = use_ok ? 0.0 : sk_mean;
                            for (std::size_t i = 0; i < nb.size(); ++i) {
                                const double vi = nb[i].data >= 0 && nb[i].node < 0
                                                      ? yv[static_cast<std::size_t>(nb[i].data)]
                                                      : val[static_cast<std::size_t>(nb[i].node)];
                                est += wk.w(static_cast<Eigen::Index>(i)) * (use_ok ? vi : vi - sk_mean);
                            }
                            m = est;
                            var = kv;
                            break;
                        }
                        nb.pop_back();   // singular: drop the farthest neighbour and retry
                        if (nb.empty()) break;
                    }
                }
                const double y = m + std::sqrt(std::max(var, 0.0)) * rng.normal();
                val[static_cast<std::size_t>(node)] = y;
                known[static_cast<std::size_t>(node)] = 1;
            }
            std::vector<float> out(n);
            for (std::size_t node = 0; node < n; ++node) {
                double v = val[node];
                const std::int64_t d = asg.node_datum[node];
                if (back) v = d >= 0 && forward ? s.v[static_cast<std::size_t>(d)] : back_transform(*table, v);
                else if (d >= 0 && !gaussian) v = s.v[static_cast<std::size_t>(d)];
                out[node] = static_cast<float>(v);
            }
            std::lock_guard lock(write_mutex);
            return stack->write(r, out);
        });
    if (!res) return res.error();
    if (notes_out) *notes_out = std::move(notes);
    return std::move(*stack);
}

SgsimOptions effective_options(SgsimOptions o, const SimParams& p) {
    if (p.max_previous_nodes >= 0) o.max_previous_nodes = p.max_previous_nodes;
    if (p.weight_set) o.weight_set = p.weight_set;
    if (p.zmin) o.zmin = p.zmin;
    if (p.zmax) o.zmax = p.zmax;
    if (p.lower_tail.option != 1 || p.lower_tail.param != 1.0) o.lower = p.lower_tail;
    if (p.upper_tail.option != 1 || p.upper_tail.param != 1.0) o.upper = p.upper_tail;
    return o;
}

Result<GridStack> Sgsim::run(const engines::SimInputs& in, const engines::SimParams& p, const GridDef& def,
                             const std::filesystem::path& storage, JobContext& ctx) {
    notes_.clear();
    return sgsim(in, p, def, storage, ctx, opt_, &notes_);
}

}  // namespace gw::estim
