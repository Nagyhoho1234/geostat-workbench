// gw_engines/src/vw/vw_common.cpp — helpers shared by the VarioWin adapters.
#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include <cmath>
#include <utility>

namespace gw::engines::vw_adapters {

Error bad_input(std::string message) {
    return make_gw_error(ErrorCode::InvalidArgument, kBadInput, std::move(message));
}

Error cancelled_error(std::string_view what) {
    return make_gw_error(ErrorCode::Cancelled, "gw.cancelled", std::string(what) + " cancelled");
}

double azimuth_to_math_deg(double azimuth) noexcept {
    double a = std::fmod(90.0 - azimuth, 360.0);
    if (a < 0.0) a += 360.0;
    return a;
}

double math_deg_to_azimuth(double math_deg) noexcept {
    double a = std::fmod(90.0 - math_deg, 360.0);
    if (a < 0.0) a += 360.0;
    return a;
}

Result<PointSet> extract_points(const Dataset& ds, const PointRequest& req) {
    const auto role_column = [&](ColumnRole role) -> const Column* {
        const auto it = ds.roles.find(role);
        if (it == ds.roles.end() || it->second.empty()) return nullptr;
        const std::size_t idx = it->second.front();
        return idx < ds.columns.size() ? &ds.columns[idx] : nullptr;
    };
    const Column* cx = role_column(ColumnRole::X);
    const Column* cy = role_column(ColumnRole::Y);
    if (!cx || !cy)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingCoordinates,
                             "dataset '" + ds.name + "' has no X and Y column roles");
    const bool is3d = ds.is3d();
    const Column* cz = is3d ? role_column(ColumnRole::Z) : nullptr;
    if (is3d && !cz)
        return make_gw_error(ErrorCode::InvalidArgument, kMissingCoordinates,
                             "dataset '" + ds.name + "': invalid Z column role");
    const Column* cv = ds.column(req.variable);
    if (!cv)
        return make_gw_error(ErrorCode::InvalidArgument, kUnknownColumn,
                             "dataset '" + ds.name + "' has no column '" + std::string(req.variable) + "'");
    const WeightSet* ws = nullptr;
    if (req.weight_set) {
        ws = ds.weight_set(*req.weight_set);
        if (!ws)
            return make_gw_error(ErrorCode::InvalidArgument, kUnknownWeightSet,
                                 "dataset '" + ds.name + "' has no weight set '" + *req.weight_set + "'");
    }
    const std::size_t n = ds.row_count();
    if (cx->values.size() != n || cy->values.size() != n || cv->values.size() != n ||
        (cz && cz->values.size() != n) || (ws && ws->w.size() != n))
        return bad_input("dataset '" + ds.name + "': columns and weights must have one value per row");

    PointSet out;
    out.is3d = is3d;
    std::vector<::vw::DataPoint> points;
    points.reserve(n);
    for (std::size_t r = 0; r < n; ++r) {
        const double x = cx->values[r];
        const double y = cy->values[r];
        const double z = cz ? cz->values[r] : 0.0;
        double v = cv->values[r];
        const double w = ws ? ws->w[r] : 1.0;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(v) ||
            !std::isfinite(w))
            continue;
        if (v < req.tmin || v >= req.tmax) continue;
        if (w <= req.min_weight) continue;
        if (req.value_transform) v = req.value_transform(v);
        ::vw::DataPoint p;
        p.x = x;
        p.y = y;
        p.values = {v};
        p.weight = w;
        if (is3d) p.z = z;
        points.push_back(std::move(p));
        out.rows.push_back(r);
    }
    out.data = ::vw::Dataset({std::string(req.variable)}, std::move(points));
    return out;
}

}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
