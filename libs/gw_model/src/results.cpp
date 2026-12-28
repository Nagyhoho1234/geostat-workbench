// gw/model/results.hpp — CrossValidation summary statistics.
#include "gw/model/results.hpp"

#include <algorithm>
#include <cmath>

namespace gw {

void summarize(CrossValidation& cv) {
    cv.mean_error = cv.mean_squared_error = cv.mean_standardized_squared_error = cv.correlation = 0.0;
    const std::size_t n = std::min(cv.true_value.size(), cv.estimate.size());
    auto used_at = [&](std::size_t i) { return std::isfinite(cv.estimate[i]) && std::isfinite(cv.true_value[i]); };
    double se = 0.0, sse = 0.0, ssse = 0.0, mt = 0.0, me = 0.0;
    std::size_t used = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!used_at(i)) continue;
        const double err = cv.estimate[i] - cv.true_value[i];
        se += err;
        sse += err * err;
        if (i < cv.variance.size() && cv.variance[i] > 0.0) ssse += err * err / cv.variance[i];
        mt += cv.true_value[i];
        me += cv.estimate[i];
        ++used;
    }
    if (used == 0) return;
    const double k = static_cast<double>(used);
    cv.mean_error = se / k;
    cv.mean_squared_error = sse / k;
    cv.mean_standardized_squared_error = ssse / k;
    mt /= k;
    me /= k;
    double cte = 0.0, ctt = 0.0, cee = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!used_at(i)) continue;
        const double a = cv.true_value[i] - mt, b = cv.estimate[i] - me;
        cte += a * b;
        ctt += a * a;
        cee += b * b;
    }
    cv.correlation = (ctt > 0.0 && cee > 0.0) ? cte / std::sqrt(ctt * cee) : 0.0;
}

}  // namespace gw
