// native.sisim — sequential indicator simulation on a 3D grid (WS11):
// continuous (cdf at thresholds) or categorical (category pdf), full or
// median IK, simple or ordinary indicator kriging, order-relation correction.
// Written from the method (Deutsch & Journel 1998, §IV.1.9, §V.3.1–V.3.2;
// Goovaerts 1997, §7.3, §8.3); no GSLIB code is translated.
#include "sim_common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <numeric>
#include <string>

namespace gw::estim {

namespace {

using engines::KrigeParams;
using engines::SimInputs;
using engines::SimParams;

struct Table {
    std::vector<double> z, w;   // sorted by z
};

// Value inside the class (lo, hi] whose cdf runs from flo to fhi, at cdf p.
// The lowest class is closed, [zmin, cut0], so data at zmin keep their weight (N-29).
double class_value(double lo, double hi, double flo, double fhi, double p, const TransformTable::Tail& tail,
                   const Table& tab, bool upper_class, bool lower_class = false) {
    const double u = fhi - flo > 1e-12 ? std::clamp((p - flo) / (fhi - flo), 0.0, 1.0) : 0.5;
    switch (tail.option) {
        case 2:
            if (tail.param > 0.0) return lo + (hi - lo) * std::pow(u, 1.0 / tail.param);
            break;
        case 3: {
            // Tabulated: the table values inside the class, each owning its
            // weight centred on it; linear between the class bounds.
            const auto b = lower_class ? std::lower_bound(tab.z.begin(), tab.z.end(), lo)
                                       : std::upper_bound(tab.z.begin(), tab.z.end(), lo);
            const auto e = std::upper_bound(tab.z.begin(), tab.z.end(), hi);
            if (b == e) break;
            const std::size_t ib = static_cast<std::size_t>(b - tab.z.begin());
            const std::size_t ie = static_cast<std::size_t>(e - tab.z.begin());
            double total = 0.0;
            for (std::size_t i = ib; i < ie; ++i) total += tab.w[i];
            if (!(total > 0.0)) break;
            double cum = 0.0, prev_c = 0.0, prev_z = lo;
            for (std::size_t i = ib; i < ie; ++i) {
                const double c = (cum + 0.5 * tab.w[i]) / total;
                if (u <= c) return c > prev_c ? prev_z + (tab.z[i] - prev_z) * (u - prev_c) / (c - prev_c) : tab.z[i];
                cum += tab.w[i];
                prev_c = c;
                prev_z = tab.z[i];
            }
            return prev_c < 1.0 ? prev_z + (hi - prev_z) * (u - prev_c) / (1.0 - prev_c) : prev_z;
        }
        case 4:
            if (upper_class && tail.param > 0.0 && lo > 0.0) {
                const double lambda = std::pow(lo, tail.param) * (1.0 - flo);
                const double q = 1.0 - p;
                if (q <= 0.0) return hi;
                return std::clamp(std::pow(lambda / q, 1.0 / tail.param), lo, hi);
            }
            break;
        default: break;
    }
    return lo + u * (hi - lo);
}

}  // namespace

Result<GridStack> sisim(const SimInputs& in, const SimParams& p, const GridDef& def,
                        const std::filesystem::path& storage, JobContext& ctx, const SisimOptions& opt_in,
                        std::vector<std::string>* notes_out) {
    std::vector<std::string> notes;
    const SisimOptions opt = effective_options(opt_in, p);   // contracts-v4: SimParams fields win
    const auto bad = [](std::string m) { return make_gw_error(ErrorCode::InvalidArgument, kSimInvalid, std::move(m)); };
    if (!in.data) return bad("sisim: no conditioning dataset");
    if (!in.indicator_models)
        return make_gw_error(ErrorCode::InvalidArgument, kSimNoModel, "sisim: no indicator model set");
    if (auto v = def.validate(); !v) return v.error();
    if (p.realizations < 1) return bad("sisim: realizations must be >= 1");
    const KrigeParams& kp = p.kriging;
    if (kp.type != KrigeParams::Type::Simple && kp.type != KrigeParams::Type::Ordinary)
        return not_implemented("sisim with kriging types other than simple and ordinary");
    if (kp.search.max_data < 1) return bad("sisim: search.max_data must be >= 1");
    const IndicatorModelSet& ims = *in.indicator_models;
    const std::vector<double>& cut = ims.cutoffs;
    const std::size_t K = cut.size();
    if (K < 1) return bad("sisim: at least one cutoff / category is needed");
    const bool median = ims.median_ik || ims.models.size() == 1;
    if (ims.models.empty() || (!median && ims.models.size() != K))
        return make_gw_error(ErrorCode::InvalidArgument, kSimNoModel,
                             "sisim: one indicator model per cutoff (or one for median IK) is needed");
    if (median && K > 1 && !ims.median_ik)
        notes.push_back("sisim: one model for " + std::to_string(K) + " cutoffs: median IK");
    const bool categorical = opt.categorical;
    for (std::size_t k = 1; k < K; ++k) {
        if (!categorical && !(cut[k] > cut[k - 1])) return bad("sisim: thresholds must increase strictly");
        if (categorical)
            for (std::size_t j = 0; j < k; ++j)
                if (cut[j] == cut[k]) return bad("sisim: categories must be distinct");
    }
    if (p.back_transform && in.transform)
        notes.push_back("sisim: the transform table is not used (indicator simulation)");

    auto samples = sim::extract_samples(*in.data, kp.variable, kp.tmin, kp.tmax, opt.weight_set, def.zmn);
    if (!samples) return samples.error();
    const sim::Samples& s = *samples;
    const double cat_tol = 1e-9;
    const auto indicator = [&](double z, std::size_t k) -> double {
        if (categorical) return std::abs(z - cut[k]) <= cat_tol * std::max(1.0, std::abs(cut[k])) ? 1.0 : 0.0;
        return indicator_code(z, cut[k]);   // cdf convention, gw/model/experimental.hpp (D-05)
    };

    // ---- global cdf / pdf (SK means) ----
    std::vector<double> global = opt.global;
    if (!global.empty() && global.size() != K) return bad("sisim: the global cdf/pdf needs one value per cutoff");
    if (global.empty()) {
        if (s.v.empty()) return bad("sisim: no data and no global cdf/pdf");
        double tw = 0.0;
        global.assign(K, 0.0);
        for (std::size_t i = 0; i < s.v.size(); ++i) {
            tw += s.w[i];
            for (std::size_t k = 0; k < K; ++k) global[k] += s.w[i] * indicator(s.v[i], k);
        }
        for (auto& gk : global) gk = tw > 0.0 ? gk / tw : 0.0;
        notes.push_back(std::string("sisim: global ") + (categorical ? "pdf" : "cdf") + " taken from the data" +
                        (opt.weight_set ? " (weighted)" : ""));
    }
    for (std::size_t k = 0; k < K; ++k) {
        if (!(global[k] >= 0.0 && global[k] <= 1.0)) return bad("sisim: global cdf/pdf values must be in [0, 1]");
        if (!categorical && k > 0 && global[k] < global[k - 1]) return bad("sisim: the global cdf must not decrease");
    }
    if (categorical) {
        const double sum = std::accumulate(global.begin(), global.end(), 0.0);
        if (!(sum > 0.0)) return bad("sisim: the global pdf sums to zero");
        if (std::abs(sum - 1.0) > 1e-6) {
            notes.push_back("sisim: global pdf rescaled to sum 1");
            for (auto& gk : global) gk /= sum;
        }
    }

    // ---- models ----
    std::vector<CovarianceModel> cov;
    for (std::size_t k = 0; k < (median ? 1 : K); ++k) {
        auto c = CovarianceModel::create(ims.models[k]);
        if (!c) return c.error();
        if (!c->bounded()) return bad("sisim: indicator models must have a sill (bounded structures only)");
        cov.push_back(std::move(*c));
    }
    const bool ordinary = kp.type == KrigeParams::Type::Ordinary;

    // ---- value range and tail table (continuous) ----
    double zmin = cut.front(), zmax = cut.back();
    Table tab;
    if (!categorical) {
        double dmin = cut.front(), dmax = cut.back();
        for (double v : s.v) {
            dmin = std::min(dmin, v);
            dmax = std::max(dmax, v);
        }
        zmin = std::min(opt.zmin.value_or(dmin), cut.front());
        zmax = std::max(opt.zmax.value_or(dmax), cut.back());
        std::vector<std::size_t> idx(s.v.size());
        std::iota(idx.begin(), idx.end(), std::size_t{0});
        std::stable_sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return s.v[a] < s.v[b]; });
        for (std::size_t i : idx) {
            tab.z.push_back(s.v[i]);
            tab.w.push_back(s.w[i]);
        }
        if (opt.upper.option == 4 && !(cut.back() > 0.0))
            notes.push_back("sisim: hyperbolic upper tail needs a positive last threshold; linear used");
    }

    // ---- geometry ----
    const sim::NodeGrid g = sim::make_node_grid(def);
    const sim::Assignment asg = sim::assign_data(g, s, p.assign_data_to_nodes);
    if (asg.dropped > 0)
        notes.push_back("sisim: " + std::to_string(asg.dropped) +
                        " data share a node with a closer datum and are not used");
    if (p.assign_data_to_nodes && !asg.free_data.empty())
        notes.push_back("sisim: " + std::to_string(asg.free_data.size()) + " data outside the grid are searched as data");
    auto tmpl = sim::build_template(g, kp.search, std::max<std::size_t>(opt.max_template, 1));
    if (!tmpl) return tmpl.error();
    if (tmpl->truncated)
        notes.push_back("sisim: node search template limited to the " + std::to_string(tmpl->off.size()) +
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
        p.realizations, ctx, "sisim",
        [&](std::int64_t r, std::size_t, const std::function<void(double)>& progress) -> Result<void> {
            sim::Rng rng(seed, static_cast<std::uint64_t>(r));
            std::vector<double> val(n, sim::kNaN);
            std::vector<char> known(n, 0);
            for (std::size_t node = 0; node < n; ++node) {
                const std::int64_t d = asg.node_datum[node];
                if (d >= 0) {
                    val[node] = s.v[static_cast<std::size_t>(d)];
                    known[node] = 1;
                }
            }
            std::vector<std::int64_t> path;
            sim::draw_path(levels, rng, path);
            std::vector<sim::Neigh> nb, nbk;
            NeighborSearch::Scratch scratch;
            std::vector<Neighbor> tmp;
            sim::KrigeWork wk;
            std::vector<double> F(K), up(K), down(K), nbv;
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
                F = global;
                if (!nb.empty() && static_cast<int>(nb.size()) >= nc.min_data) {
                    // Kriging of indicator k with model m on the neighbours nbk.
                    const auto estimate = [&](std::size_t m, auto&& apply) {
                        nbk = nb;
                        for (;;) {
                            double kv = 0.0;
                            if (sim::krige(cov[m], nbk, x0, y0, z0, ordinary, wk, kv)) {
                                nbv.resize(nbk.size());
                                for (std::size_t i = 0; i < nbk.size(); ++i)
                                    nbv[i] = nbk[i].data >= 0 && nbk[i].node < 0
                                                 ? s.v[static_cast<std::size_t>(nbk[i].data)]
                                                 : val[static_cast<std::size_t>(nbk[i].node)];
                                apply();
                                return;
                            }
                            nbk.pop_back();
                            if (nbk.empty()) return;   // global value stays
                        }
                    };
                    const auto ik = [&](std::size_t kk) {
                        double est = ordinary ? 0.0 : global[kk];
                        for (std::size_t i = 0; i < nbk.size(); ++i) {
                            const double ind = indicator(nbv[i], kk);
                            est += wk.w(static_cast<Eigen::Index>(i)) * (ordinary ? ind : ind - global[kk]);
                        }
                        F[kk] = est;
                    };
                    if (median) {
                        estimate(0, [&] {
                            for (std::size_t kk = 0; kk < K; ++kk) ik(kk);
                        });
                    } else {
                        for (std::size_t kk = 0; kk < K; ++kk) estimate(kk, [&] { ik(kk); });
                    }
                }
                // Order relations.
                for (auto& f : F) f = std::clamp(f, 0.0, 1.0);
                double z;
                const double u = rng.uniform();
                if (categorical) {
                    double sum = std::accumulate(F.begin(), F.end(), 0.0);
                    if (!(sum > 0.0)) {
                        F = global;
                        sum = 1.0;
                    }
                    double cum = 0.0;
                    std::size_t pick = K - 1;
                    for (std::size_t kk = 0; kk < K; ++kk) {
                        cum += F[kk] / sum;
                        if (u <= cum) {
                            pick = kk;
                            break;
                        }
                    }
                    z = cut[pick];
                } else {
                    up[0] = F[0];
                    for (std::size_t kk = 1; kk < K; ++kk) up[kk] = std::max(up[kk - 1], F[kk]);
                    down[K - 1] = F[K - 1];
                    for (std::size_t kk = K - 1; kk-- > 0;) down[kk] = std::min(down[kk + 1], F[kk]);
                    for (std::size_t kk = 0; kk < K; ++kk) F[kk] = 0.5 * (up[kk] + down[kk]);
                    std::size_t cls = K;   // first cutoff with u <= F
                    for (std::size_t kk = 0; kk < K; ++kk)
                        if (u <= F[kk]) {
                            cls = kk;
                            break;
                        }
                    if (cls == 0)
                        z = class_value(zmin, cut[0], 0.0, F[0], u, opt.lower, tab, false, true);
                    else if (cls == K)
                        z = class_value(cut[K - 1], zmax, F[K - 1], 1.0, u, opt.upper, tab, true);
                    else
                        z = class_value(cut[cls - 1], cut[cls], F[cls - 1], F[cls], u, opt.middle, tab, false);
                }
                val[static_cast<std::size_t>(node)] = z;
                known[static_cast<std::size_t>(node)] = 1;
            }
            std::vector<float> out(n);
            for (std::size_t node = 0; node < n; ++node) out[node] = static_cast<float>(val[node]);
            std::lock_guard lock(write_mutex);
            return stack->write(r, out);
        });
    if (!res) return res.error();
    if (notes_out) *notes_out = std::move(notes);
    return std::move(*stack);
}

SisimOptions effective_options(SisimOptions o, const SimParams& p) {
    if (p.categorical) o.categorical = true;
    if (!p.global_distribution.empty()) o.global = p.global_distribution;
    if (p.max_previous_nodes >= 0) o.max_previous_nodes = p.max_previous_nodes;
    if (p.weight_set) o.weight_set = p.weight_set;
    if (p.zmin) o.zmin = p.zmin;
    if (p.zmax) o.zmax = p.zmax;
    const auto set = [](const TransformTable::Tail& t) { return t.option != 1 || t.param != 1.0; };
    if (set(p.lower_tail)) o.lower = p.lower_tail;
    if (set(p.middle_tail)) o.middle = p.middle_tail;
    if (set(p.upper_tail)) o.upper = p.upper_tail;
    return o;
}

Result<GridStack> Sisim::run(const engines::SimInputs& in, const engines::SimParams& p, const GridDef& def,
                             const std::filesystem::path& storage, JobContext& ctx) {
    notes_.clear();
    return sisim(in, p, def, storage, ctx, opt_, &notes_);
}

}  // namespace gw::estim
