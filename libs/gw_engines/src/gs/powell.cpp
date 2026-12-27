// Bounded Powell minimiser (new code, WS7a). See powell.hpp.
#include "powell.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace gw::engines::gsadapt {

namespace {

constexpr double kGolden = 0.3819660112501051;  // (3 - sqrt(5)) / 2

// Feasible step interval [tmin, tmax] of x + t*d inside the box.
std::pair<double, double> feasible_interval(const std::vector<double>& x, const std::vector<double>& d,
                                            const std::vector<double>& lo, const std::vector<double>& hi) {
    double tmin = -std::numeric_limits<double>::infinity();
    double tmax = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (d[i] == 0.0) continue;
        double a = (lo[i] - x[i]) / d[i];
        double b = (hi[i] - x[i]) / d[i];
        if (a > b) std::swap(a, b);
        tmin = std::max(tmin, a);
        tmax = std::min(tmax, b);
    }
    if (tmin > 0.0) tmin = 0.0;
    if (tmax < 0.0) tmax = 0.0;
    return {tmin, tmax};
}

// Brent's minimisation of h on [a, b] (Numerical Recipes "brent" without a
// prior bracket: the segment itself is the bracket), started from t = 0.
template <class H>
double brent(H&& h, double a, double b, double f0, int max_iter, double tol, double& fmin) {
    double x = std::clamp(0.0, a, b), w = x, v = x;
    double fx = f0, fw = f0, fv = f0;
    double d = 0.0, e = 0.0;
    for (int it = 0; it < max_iter; ++it) {
        const double xm = 0.5 * (a + b);
        const double tol1 = tol * (1.0 + std::abs(x)) + 1e-12;
        const double tol2 = 2.0 * tol1;
        if (std::abs(x - xm) <= tol2 - 0.5 * (b - a)) break;
        bool golden = true;
        if (std::abs(e) > tol1) {
            double r = (x - w) * (fx - fv);
            double q = (x - v) * (fx - fw);
            double p = (x - v) * q - (x - w) * r;
            q = 2.0 * (q - r);
            if (q > 0.0) p = -p;
            q = std::abs(q);
            const double etemp = e;
            e = d;
            if (!(std::abs(p) >= std::abs(0.5 * q * etemp) || p <= q * (a - x) || p >= q * (b - x))) {
                d = p / q;
                const double u = x + d;
                if (u - a < tol2 || b - u < tol2) d = (xm - x >= 0.0) ? tol1 : -tol1;
                golden = false;
            }
        }
        if (golden) {
            e = (x >= xm) ? a - x : b - x;
            d = kGolden * e;
        }
        const double u = (std::abs(d) >= tol1) ? x + d : x + ((d >= 0.0) ? tol1 : -tol1);
        const double fu = h(u);
        if (fu <= fx) {
            if (u >= x) a = x; else b = x;
            v = w; fv = fw;
            w = x; fw = fx;
            x = u; fx = fu;
        } else {
            if (u < x) a = u; else b = u;
            if (fu <= fw || w == x) {
                v = w; fv = fw;
                w = u; fw = fu;
            } else if (fu <= fv || v == x || v == w) {
                v = u; fv = fu;
            }
        }
    }
    fmin = fx;
    return x;
}

}  // namespace

PowellResult powell_minimize(const std::function<double(const std::vector<double>&)>& f,
                             std::vector<double> x0, const std::vector<double>& lower,
                             const std::vector<double>& upper, const PowellOptions& opt,
                             const std::function<bool()>& cancel) {
    PowellResult res;
    const std::size_t n = x0.size();
    for (std::size_t i = 0; i < n; ++i) x0[i] = std::clamp(x0[i], lower[i], upper[i]);
    res.x = std::move(x0);
    auto eval = [&](const std::vector<double>& x) {
        ++res.evaluations;
        return f(x);
    };
    res.f = eval(res.x);
    if (n == 0) {
        res.converged = true;
        return res;
    }
    // Initial directions: unit steps scaled to each parameter's box width.
    std::vector<std::vector<double>> dirs(n, std::vector<double>(n, 0.0));
    for (std::size_t i = 0; i < n; ++i) {
        const double w = upper[i] - lower[i];
        dirs[i][i] = (std::isfinite(w) && w > 0.0) ? w : 1.0;
    }

    std::vector<double> trial(n);
    auto line_min = [&](std::vector<double>& x, double& fx, const std::vector<double>& d) {
        const auto [ta, tb] = feasible_interval(x, d, lower, upper);
        if (!(tb > ta)) return 0.0;
        auto h = [&](double t) {
            for (std::size_t i = 0; i < n; ++i) trial[i] = std::clamp(x[i] + t * d[i], lower[i], upper[i]);
            return eval(trial);
        };
        double fnew = fx;
        const double t = brent(h, ta, tb, fx, opt.brent_max_iterations, opt.brent_tolerance, fnew);
        const double dec = fx - fnew;
        if (fnew < fx) {
            for (std::size_t i = 0; i < n; ++i) x[i] = std::clamp(x[i] + t * d[i], lower[i], upper[i]);
            fx = fnew;
        }
        (void)t;
        return dec > 0.0 ? dec : 0.0;
    };

    for (res.iterations = 0; res.iterations < opt.max_iterations;) {
        ++res.iterations;
        const double f_start = res.f;
        const std::vector<double> x_start = res.x;
        std::size_t big_i = 0;
        double big_dec = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            if (cancel && cancel()) {
                res.cancelled = true;
                return res;
            }
            const double dec = line_min(res.x, res.f, dirs[i]);
            if (dec > big_dec) {
                big_dec = dec;
                big_i = i;
            }
        }
        if (2.0 * (f_start - res.f) <= opt.tolerance * (std::abs(f_start) + std::abs(res.f)) + 1e-300) {
            res.converged = true;
            break;
        }
        // Extrapolated point and the new conjugate direction (Powell's rule).
        std::vector<double> d_new(n), x_ext(n);
        for (std::size_t i = 0; i < n; ++i) {
            d_new[i] = res.x[i] - x_start[i];
            x_ext[i] = std::clamp(2.0 * res.x[i] - x_start[i], lower[i], upper[i]);
        }
        const double f_ext = eval(x_ext);
        if (f_ext < f_start) {
            const double t = 2.0 * (f_start - 2.0 * res.f + f_ext) * std::pow(f_start - res.f - big_dec, 2) -
                             big_dec * std::pow(f_start - f_ext, 2);
            if (t < 0.0) {
                line_min(res.x, res.f, d_new);
                dirs[big_i] = dirs[n - 1];
                dirs[n - 1] = d_new;
            }
        }
    }
    return res;
}

}  // namespace gw::engines::gsadapt
