// Shared helpers of the Gridding Studio adapters (WS7a). See gs_bridge.hpp.
#if defined(GW_HAVE_GS_GRIDDING)

#include "gs_bridge.hpp"

#include "gw/model/convention/convert.hpp"

#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace gw::engines::gsadapt {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double wrap180(double deg) noexcept {
    double a = std::fmod(deg, 180.0);
    if (a < 0.0) a += 180.0;
    return a;
}

}  // namespace

Result<Samples> extract_samples(const Dataset& data, std::string_view variable, double tmin, double tmax) {
    if (data.is3d())
        return make_gw_error(ErrorCode::InvalidArgument, kNot2D,
                             "the Gridding Studio engines are 2D; dataset '" + data.name + "' has a Z column");
    const auto col_of = [&](ColumnRole r) -> const Column* {
        const auto it = data.roles.find(r);
        if (it == data.roles.end() || it->second.empty()) return nullptr;
        const std::size_t i = it->second.front();
        return i < data.columns.size() ? &data.columns[i] : nullptr;
    };
    const Column* cx = col_of(ColumnRole::X);
    const Column* cy = col_of(ColumnRole::Y);
    const Column* cv = data.column(variable);
    if (!cx || !cy)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn, "dataset has no X/Y columns");
    if (!cv)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingColumn,
                             "no column named '" + std::string(variable) + "'");
    const std::size_t n = std::min({cx->values.size(), cy->values.size(), cv->values.size()});
    Samples s;
    s.points.reserve(n);
    s.rows.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double x = cx->values[i], y = cy->values[i], v = cv->values[i];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(v)) continue;
        if (v < tmin || v >= tmax) continue;
        s.points.push_back({x, y, v});
        s.rows.push_back(i);
    }
    if (s.points.empty())
        return make_gw_error(ErrorCode::InvalidArgument, kNoData, "no valid samples after trimming");
    return s;
}

std::vector<gs::core::Point3D> to_point3d(const Samples& s) {
    std::vector<gs::core::Point3D> out;
    out.reserve(s.points.size());
    for (const auto& p : s.points) out.push_back({p.x, p.y, p.z});
    return out;
}

double azimuth_from_gs_angle(double theta_deg) noexcept { return wrap180(90.0 - theta_deg); }
double gs_angle_from_azimuth(double azimuth_deg) noexcept { return wrap180(90.0 - azimuth_deg); }

// The WS7a local horizontal-only fallback was removed at integration I1:
// WS5's converters (src/convention/convert_gs2d.cpp) are always compiled with
// gs_gridding when this file is.
Result<gs::gridding::VariogramModel> to_gs_model(const VariogramModel& m, std::vector<std::string>* notes) {
    gs::gridding::VariogramModel out;
    auto r = convention::to_gs2d(m, out);
    if (!r) return r.error();
    if (notes)
        for (const auto& n : *r) notes->push_back(n.text);
    return out;
}

Result<VariogramModel> from_gs_model(const gs::gridding::VariogramModel& g) {
    auto r = convention::from_gs2d(g);
    if (!r) return r.error();
    return std::move(r->value);
}

double nodata_to_nan(double v) noexcept {
    return (std::isnan(v) || v == gs::core::kNoDataValue) ? kNaN : v;
}

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
