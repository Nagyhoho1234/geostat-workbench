// contracts-v3: rasterize_sector_curves (moved from WS9's VariogramMapTab at I2).
#include "gw/engines/services.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace gw::engines {

VariogramMap rasterize_sector_curves(const ExperimentalVariogram& ev, int nsectors) {
    VariogramMap map;
    const int nlags = std::max(1, ev.nlags);
    const double lag = ev.lag_spacing > 0.0 ? ev.lag_spacing : 1.0;
    // Cells of half a lag, so the first lag bin [0, lag) shows as a ring around (0, 0).
    const double cell = 0.5 * lag;
    const std::int64_t n = 4 * static_cast<std::int64_t>(nlags) + 1;
    map.lag_grid.nx = n;
    map.lag_grid.ny = n;
    map.lag_grid.nz = 1;
    map.lag_grid.xsiz = cell;
    map.lag_grid.ysiz = cell;
    map.lag_grid.xmn = -cell * static_cast<double>(2 * nlags);
    map.lag_grid.ymn = -cell * static_cast<double>(2 * nlags);
    map.lag_spacing = lag;    // M4/D-06: the nominal request, not derived from the raster
    map.nlags = nlags;
    map.standardized = ev.standardized;
    if (!ev.curves.empty()) {
        map.est = ev.curves.front().est;
        map.head = ev.curves.front().head;
        map.tail = ev.curves.front().tail;
    }
    const auto cells = static_cast<std::size_t>(n * n);
    map.values.assign(cells, std::numeric_limits<double>::quiet_NaN());
    map.pairs.assign(cells, 0);
    if (nsectors <= 0 || ev.curves.size() < static_cast<std::size_t>(nsectors)) return map;
    const double sector = 180.0 / nsectors;
    // N-4: engines may skip empty lag bins, so curves[k].lags is sparse. Index each
    // curve by its nominal bin [k·lag, (k+1)·lag) taken from lag_center.
    std::vector<std::vector<const LagBin*>> dense(static_cast<std::size_t>(nsectors));
    for (std::size_t k = 0; k < dense.size(); ++k) {
        dense[k].assign(static_cast<std::size_t>(nlags), nullptr);
        for (const LagBin& b : ev.curves[k].lags) {
            if (!std::isfinite(b.lag_center) || b.lag_center < 0.0) continue;
            const double slot = std::floor(b.lag_center / lag);
            if (slot < static_cast<double>(nlags)) dense[k][static_cast<std::size_t>(slot)] = &b;
        }
    }
    for (std::int64_t iy = 0; iy < n; ++iy) {
        for (std::int64_t ix = 0; ix < n; ++ix) {
            const double x = map.lag_grid.xmn + static_cast<double>(ix) * cell;
            const double y = map.lag_grid.ymn + static_cast<double>(iy) * cell;
            const double h = std::hypot(x, y);
            if (h <= 0.0) continue;
            // Fixed bins [k·lag, (k+1)·lag) as the polar grid reports them.
            const auto bin = static_cast<std::size_t>(std::floor(h / lag));
            const double az = std::fmod(std::atan2(x, y) * 180.0 / std::numbers::pi + 360.0, 180.0);
            const auto k = static_cast<std::size_t>(std::lround(az / sector)) % static_cast<std::size_t>(nsectors);
            if (bin >= static_cast<std::size_t>(nlags) || !dense[k][bin]) continue;
            const LagBin& b = *dense[k][bin];
            const auto idx = static_cast<std::size_t>(ix + n * iy);
            map.pairs[idx] = b.pairs;
            if (b.pairs > 0) map.values[idx] = b.value;
        }
    }
    return map;
}

}  // namespace gw::engines
