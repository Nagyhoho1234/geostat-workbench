#include "gw/model/model_curve.hpp"

#include <cmath>
#include <numbers>

namespace gw {

DirectionalCurve model_curve(const VariogramModel& model, const Direction3& dir, double lag, int nlags) {
    DirectionalCurve c;
    c.dir = dir;
    c.est = Estimator::Semivariogram;
    const double deg = std::numbers::pi / 180.0;
    const double az = dir.azimuth * deg;
    const double dip = dir.dip * deg;
    // Unit vector: x east, y north, z up.
    const double ux = std::cos(dip) * std::sin(az);
    const double uy = std::cos(dip) * std::cos(az);
    const double uz = std::sin(dip);
    for (int k = 1; k <= nlags; ++k) {
        const double h = lag * static_cast<double>(k);
        LagBin b;
        b.lag_center = h;
        b.mean_distance = h;
        b.value = model.gamma(h * ux, h * uy, h * uz);
        b.pairs = 0;
        c.lags.push_back(b);
    }
    return c;
}

std::vector<DirectionalCurve> model_curves_like(const VariogramModel& model, const ExperimentalVariogram& ev) {
    std::vector<DirectionalCurve> out;
    const double lag = ev.lag_spacing > 0.0 ? ev.lag_spacing : 1.0;
    const int nlags = ev.nlags > 0 ? ev.nlags : 10;
    for (const auto& src : ev.curves) {
        // N-46: under GridSteps every curve has its own step (lag_spacing is only the
        // first curve's), so sample each model curve at its own step length.
        double clag = lag;
        if (ev.bin_layout == BinLayout::GridSteps && !src.lags.empty() && src.lags.front().lag_center > 0.0)
            clag = src.lags.front().lag_center;
        DirectionalCurve c = model_curve(model, src.dir, clag, nlags);
        c.head = src.head;
        c.tail = src.tail;
        out.push_back(std::move(c));
    }
    return out;
}

}  // namespace gw
