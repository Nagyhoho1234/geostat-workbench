// gw/model/lmc_fit.hpp — Goulard–Voltz fit of a linear model of coregionalization.
#include "gw/model/lmc_fit.hpp"

#include "gw/model/convention/convert.hpp"

#include <cmath>
#include <numbers>
#include <string>
#include <vector>

namespace gw {
namespace {

using Matrix = std::vector<std::vector<double>>;

Error invalid(std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, convention::kInvalidModel, "LMC fit: " + std::move(msg));
}

struct Obs {
    std::size_t i, j;
    double value, weight;
    std::vector<double> g;   // g_k at the lag; index 0 = nugget when fitted
};

}  // namespace

Result<LmcFitResult> fit_lmc_goulard_voltz(const LmcFitInput& in) {
    const std::size_t n = in.variables.size();
    if (n == 0) return invalid("no variables");
    if (in.basic.empty() && !in.fit_nugget) return invalid("no basic structures");
    std::vector<VariogramModel> unit(in.basic.size());
    for (std::size_t k = 0; k < in.basic.size(); ++k) {
        unit[k].structures = {in.basic[k]};
        unit[k].structures[0].sill = 1.0;
        if (auto v = unit[k].validate(); !v) return invalid("basic structure " + std::to_string(k + 1) + ": " + v.error().message);
    }
    const std::size_t off = in.fit_nugget ? 1 : 0;
    const std::size_t nk = off + in.basic.size();

    std::vector<Obs> obs;
    std::vector<std::vector<bool>> seen(n, std::vector<bool>(n, false));
    for (const auto& c : in.curves) {
        if (c.i >= n || c.j >= n) return invalid("a curve names a variable index out of range");
        const std::size_t a = std::min(c.i, c.j), b = std::max(c.i, c.j);
        constexpr double deg = std::numbers::pi / 180.0;
        const double az = c.curve.dir.azimuth * deg, dip = c.curve.dir.dip * deg;
        const double ux = std::sin(az) * std::cos(dip), uy = std::cos(az) * std::cos(dip), uz = std::sin(dip);
        for (const auto& bin : c.curve.lags) {
            if (bin.pairs <= 0 || is_zero_lag(bin) || !std::isfinite(bin.value)) continue;
            const double h = bin.mean_distance > 0.0 ? bin.mean_distance : bin.lag_center;
            if (!(h > 0.0)) continue;
            Obs o{a, b, bin.value, 1.0, std::vector<double>(nk, 1.0)};
            switch (in.weight) {
                case LmcFitInput::Weight::Pairs: o.weight = static_cast<double>(bin.pairs); break;
                case LmcFitInput::Weight::PairsOverDistanceSquared: o.weight = static_cast<double>(bin.pairs) / (h * h); break;
                case LmcFitInput::Weight::Equal: break;
            }
            for (std::size_t k = 0; k < in.basic.size(); ++k) o.g[off + k] = unit[k].gamma(h * ux, h * uy, h * uz);
            obs.push_back(std::move(o));
            seen[a][b] = true;
        }
    }
    for (std::size_t a = 0; a < n; ++a)
        for (std::size_t b = a; b < n; ++b)
            if (!seen[a][b])
                return invalid("no usable lag for " + in.variables[a] + (a == b ? "" : " x " + in.variables[b]));

    // Per-entry normal-equation denominators Σ w g_k².
    std::vector<Matrix> den(nk, Matrix(n, std::vector<double>(n, 0.0)));
    for (const auto& o : obs)
        for (std::size_t k = 0; k < nk; ++k) den[k][o.i][o.j] += o.weight * o.g[k] * o.g[k];

    // Start: the sill of each pair's curve spread evenly over the structures.
    std::vector<Matrix> B(nk, Matrix(n, std::vector<double>(n, 0.0)));
    {
        Matrix sum(n, std::vector<double>(n, 0.0)), wsum(n, std::vector<double>(n, 0.0));
        for (const auto& o : obs) {
            sum[o.i][o.j] += o.weight * o.value;
            wsum[o.i][o.j] += o.weight;
        }
        for (std::size_t a = 0; a < n; ++a)
            for (std::size_t b = a; b < n; ++b) {
                const double s = wsum[a][b] > 0.0 ? sum[a][b] / wsum[a][b] : 0.0;
                for (std::size_t k = 0; k < nk; ++k) B[k][a][b] = B[k][b][a] = s / static_cast<double>(nk);
            }
        for (auto& m : B) m = nearest_psd(m);
    }
    auto wss = [&] {
        double s = 0.0;
        for (const auto& o : obs) {
            double m = 0.0;
            for (std::size_t k = 0; k < nk; ++k) m += B[k][o.i][o.j] * o.g[k];
            s += o.weight * (o.value - m) * (o.value - m);
        }
        return s;
    };

    LmcFitResult r;
    double scale = 0.0;   // Σ w γ̂²: the convergence test is relative to the data, not to the residual
    for (const auto& o : obs) scale += o.weight * o.value * o.value;
    double prev = wss();
    for (int it = 1; it <= in.max_iterations; ++it) {
        r.iterations = it;
        for (std::size_t k = 0; k < nk; ++k) {
            Matrix num(n, std::vector<double>(n, 0.0));
            for (const auto& o : obs) {
                double rest = o.value;
                for (std::size_t l = 0; l < nk; ++l)
                    if (l != k) rest -= B[l][o.i][o.j] * o.g[l];
                num[o.i][o.j] += o.weight * o.g[k] * rest;
            }
            Matrix upd(n, std::vector<double>(n, 0.0));
            for (std::size_t a = 0; a < n; ++a)
                for (std::size_t b = a; b < n; ++b) {
                    const double v = den[k][a][b] > 0.0 ? num[a][b] / den[k][a][b] : 0.0;
                    upd[a][b] = upd[b][a] = v;
                }
            B[k] = nearest_psd(upd);
        }
        const double cur = wss();
        if (std::abs(prev - cur) <= in.tolerance * std::max(scale, 1e-300)) {
            r.converged = true;
            prev = cur;
            break;
        }
        prev = cur;
    }
    r.weighted_ss = prev;

    LmcMatrices m;
    m.basic = in.basic;
    m.nugget_micro = in.fit_nugget ? B[0] : Matrix(n, std::vector<double>(n, 0.0));
    m.nugget_error = Matrix(n, std::vector<double>(n, 0.0));
    for (std::size_t k = 0; k < in.basic.size(); ++k) m.sills.push_back(B[off + k]);
    r.model = CoregionalizationModel::from_matrices(in.variables, m);
    r.model.notes = "Goulard-Voltz fit, " + std::to_string(obs.size()) + " lags, " + std::to_string(r.iterations) +
                    " iterations" + (r.converged ? "" : " (not converged)");
    if (!r.converged)
        r.notes.push_back("the fit stopped after " + std::to_string(in.max_iterations) + " iterations without converging");
    return r;
}

}  // namespace gw
