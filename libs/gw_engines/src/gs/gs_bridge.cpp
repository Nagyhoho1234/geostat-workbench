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

std::optional<gs::gridding::VariogramModelType> gs_type(StructureType t) noexcept {
    using G = gs::gridding::VariogramModelType;
    switch (t) {
        case StructureType::Spherical: return G::Spherical;
        case StructureType::Exponential: return G::Exponential;
        case StructureType::Gaussian: return G::Gaussian;
        case StructureType::Linear: return G::Linear;
        case StructureType::Power: return G::Power;
        case StructureType::Logarithmic: return G::Logarithmic;
        case StructureType::Quadratic: return G::Quadratic;
        case StructureType::RationalQuadratic: return G::RationalQuadratic;
        case StructureType::Wave: return G::Wave;
        case StructureType::Cubic: return G::Cubic;
        case StructureType::Pentaspherical: return G::Pentaspherical;
        case StructureType::HoleEffectCos: return std::nullopt;
    }
    return std::nullopt;
}

std::optional<StructureType> unified_type(gs::gridding::VariogramModelType t) noexcept {
    using G = gs::gridding::VariogramModelType;
    switch (t) {
        case G::Spherical: return StructureType::Spherical;
        case G::Exponential: return StructureType::Exponential;
        case G::Gaussian: return StructureType::Gaussian;
        case G::Linear: return StructureType::Linear;
        case G::Power: return StructureType::Power;
        case G::Logarithmic: return StructureType::Logarithmic;
        case G::Quadratic: return StructureType::Quadratic;
        case G::RationalQuadratic: return StructureType::RationalQuadratic;
        case G::Wave: return StructureType::Wave;
        case G::Cubic: return StructureType::Cubic;
        case G::Pentaspherical: return StructureType::Pentaspherical;
        case G::Nugget: return std::nullopt;
    }
    return std::nullopt;
}

bool is_not_implemented(const Error& e) noexcept { return detail_code(e) == kNotImplemented; }

// Horizontal case of the unified -> GS rule (plan §3.4.3). The major axis of
// a GS component lies along theta with length A, the minor axis has A / rho.
Result<gs::gridding::VariogramModel> local_to_gs(const VariogramModel& m) {
    gs::gridding::VariogramModel out;
    out.nugget_error = m.nugget_error;
    out.nugget_micro = m.nugget_micro;
    for (std::size_t i = 0; i < m.structures.size(); ++i) {
        const Structure& s = m.structures[i];
        const auto t = gs_type(s.type);
        if (!t)
            return make_gw_error(ErrorCode::InvalidArgument, convention::kUnsupportedType,
                                 "structure " + std::to_string(i + 1) +
                                     ": hole-effect cosine has no Gridding Studio equivalent");
        const bool horizontal_aniso = s.aniso.anis1 != 1.0;
        const bool any_aniso = horizontal_aniso || s.aniso.anis2 != 1.0;
        if (any_aniso && (s.aniso.dip != 0.0 || s.aniso.plunge != 0.0))
            return not_implemented("horizontal section of a dipping/plunging structure (WS5 to_gs2d)");
        if (!(s.aniso.anis1 > 0.0) || !std::isfinite(s.aniso.anis1))
            return make_gw_error(ErrorCode::InvalidArgument, convention::kInvalidModel,
                                 "structure " + std::to_string(i + 1) + ": anis1 must be > 0");
        gs::gridding::VariogramComponent c;
        c.type = *t;
        c.scale = s.sill;
        c.range = s.length;
        c.power = s.power;
        if (!horizontal_aniso) {
            c.anisotropy = {1.0, 0.0};
        } else if (s.aniso.anis1 < 1.0) {
            c.anisotropy = {1.0 / s.aniso.anis1, wrap180(90.0 - s.aniso.azimuth)};
        } else {  // minor > major: the long axis is perpendicular to the azimuth
            c.anisotropy = {s.aniso.anis1, wrap180(-s.aniso.azimuth)};
            c.range = s.length * s.aniso.anis1;
        }
        out.components.push_back(c);
    }
    return out;
}

Result<VariogramModel> local_from_gs(const gs::gridding::VariogramModel& g) {
    VariogramModel m;
    m.nugget_error = g.nugget_error;
    m.nugget_micro = g.nugget_micro;
    m.vertical_defined = false;
    for (const auto& c : g.components) {
        if (c.type == gs::gridding::VariogramModelType::Nugget) {
            m.nugget_micro += c.scale;
            continue;
        }
        const auto t = unified_type(c.type);
        if (!t) return make_gw_error(ErrorCode::InvalidArgument, convention::kUnsupportedType, "unknown GS type");
        Structure s;
        s.type = *t;
        s.sill = c.scale;
        s.length = c.range;
        s.power = c.power;
        const double rho = c.anisotropy.ratio;
        if (rho != 1.0) {
            s.aniso.anis1 = 1.0 / rho;
            double az = 90.0 - c.anisotropy.angle_degrees;
            az = std::fmod(az, 360.0);
            if (az < 0.0) az += 360.0;
            s.aniso.azimuth = az;
        }
        m.structures.push_back(s);
    }
    return m;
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

Result<gs::gridding::VariogramModel> to_gs_model(const VariogramModel& m, std::vector<std::string>* notes) {
    gs::gridding::VariogramModel out;
    auto r = convention::to_gs2d(m, out);
    if (r) {
        if (notes)
            for (const auto& n : *r) notes->push_back(n.text);
        return out;
    }
    if (!is_not_implemented(r.error())) return r.error();
    return local_to_gs(m);
}

Result<VariogramModel> from_gs_model(const gs::gridding::VariogramModel& g) {
    auto r = convention::from_gs2d(g);
    if (r) return std::move(r->value);
    if (!is_not_implemented(r.error())) return r.error();
    return local_from_gs(g);
}

double nodata_to_nan(double v) noexcept {
    return (std::isnan(v) || v == gs::core::kNoDataValue) ? kNaN : v;
}

}  // namespace gw::engines::gsadapt

#endif  // GW_HAVE_GS_GRIDDING
