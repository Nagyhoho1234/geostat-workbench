// gw/gslib/exchange.hpp — the one export rule for data handed to GSLIB.
#include "gw/gslib/exchange.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::gslib::exchange {

std::array<double, 3> auto_shift(const Dataset& ds) {
    std::array<double, 3> s{0.0, 0.0, 0.0};
    const ColumnRole axes[3] = {ColumnRole::X, ColumnRole::Y, ColumnRole::Z};
    for (std::size_t a = 0; a < 3; ++a) {
        auto it = ds.roles.find(axes[a]);
        if (it == ds.roles.end() || it->second.empty() || it->second.front() >= ds.columns.size()) continue;
        double lo = std::numeric_limits<double>::infinity(), amax = 0.0;
        for (double v : ds.columns[it->second.front()].values) {
            if (!std::isfinite(v)) continue;
            lo = std::min(lo, v);
            amax = std::max(amax, std::abs(v));
        }
        if (amax > 1.0e5 && std::isfinite(lo)) s[a] = std::floor(lo / 1000.0) * 1000.0;
    }
    return s;
}

std::array<double, 3> export_shift(const Dataset& ds, const std::optional<std::array<double, 3>>& explicit_shift) {
    if (explicit_shift) return *explicit_shift;
    if (ds.origin_shift) return *ds.origin_shift;
    return auto_shift(ds);
}

geoeas::WriteOptions point_write_options() {
    geoeas::WriteOptions wo;
    wo.unest = kMissingHigh;
    return wo;
}

Result<geoeas::Table> point_table(const Dataset& ds, const geoeas::PointExport& pe, const std::array<double, 3>& shift) {
    Dataset copy = ds;
    if (shift != std::array<double, 3>{0.0, 0.0, 0.0}) copy.origin_shift = shift;
    else copy.origin_shift.reset();
    geoeas::PointExport e = pe;
    e.apply_origin_shift = true;
    return geoeas::from_dataset(copy, e);
}

Result<void> write_points(const std::filesystem::path& path, const Dataset& ds, const geoeas::PointExport& pe,
                          const std::array<double, 3>& shift) {
    auto t = point_table(ds, pe, shift);
    if (!t) return t.error();
    return geoeas::write(path, *t, point_write_options());
}

}  // namespace gw::gslib::exchange
