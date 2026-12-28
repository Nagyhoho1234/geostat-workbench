// Gridding Studio 2D ↔ unified converters (docs/plan.md §3.4.3), declared in
// gw/model/convention/convert.hpp.
//
// unified → GS uses the horizontal section of each structure's anisotropy
// ellipsoid: with P = diag(1, 1/anis1, 1/anis2) · R restricted to its x and y
// columns (3×2), the reduced distance of a horizontal separation d is
// ‖P d‖ / A. The singular value decomposition of P (one-sided Jacobi, one
// rotation) gives the 2D ellipse: the direction of the smaller singular value
// σ_min is the GS major axis θ, A' = A / σ_min and ρ = σ_max / σ_min. This is
// exact for every separation with dz = 0, dipping and plunging models included.
//
// The implementation needs gs_gridding's variogram_models.hpp. gw_engines gains
// that include path when WS7a links gs_gridding; until then this file compiles
// to stubs returning gw.not_implemented.
#include "gw/model/convention/convert.hpp"

#if __has_include("variogram_models.hpp")
#define GW_HAVE_GS_MODEL 1
#include "variogram_models.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#endif

namespace gw::convention {

#if defined(GW_HAVE_GS_MODEL)
namespace {

namespace gsg = gs::gridding;

Error refuse(std::string_view code, std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, code, std::move(msg));
}

double reduce(double a, double period) {
    double r = std::fmod(a, period);
    if (r < 0.0) r += period;
    if (r >= period) r = 0.0;
    return r;
}

std::string where(std::size_t i) { return "structure " + std::to_string(i + 1) + ": "; }

std::optional<StructureType> from_gs_type(gsg::VariogramModelType t) {
    switch (t) {
        case gsg::VariogramModelType::Spherical: return StructureType::Spherical;
        case gsg::VariogramModelType::Exponential: return StructureType::Exponential;
        case gsg::VariogramModelType::Gaussian: return StructureType::Gaussian;
        case gsg::VariogramModelType::Linear: return StructureType::Linear;
        case gsg::VariogramModelType::Power: return StructureType::Power;
        case gsg::VariogramModelType::Logarithmic: return StructureType::Logarithmic;
        case gsg::VariogramModelType::Quadratic: return StructureType::Quadratic;
        case gsg::VariogramModelType::RationalQuadratic: return StructureType::RationalQuadratic;
        case gsg::VariogramModelType::Wave: return StructureType::Wave;
        case gsg::VariogramModelType::Cubic: return StructureType::Cubic;
        case gsg::VariogramModelType::Pentaspherical: return StructureType::Pentaspherical;
        case gsg::VariogramModelType::Nugget: return std::nullopt;
    }
    return std::nullopt;
}

std::optional<gsg::VariogramModelType> to_gs_type(StructureType t) {
    switch (t) {
        case StructureType::Spherical: return gsg::VariogramModelType::Spherical;
        case StructureType::Exponential: return gsg::VariogramModelType::Exponential;
        case StructureType::Gaussian: return gsg::VariogramModelType::Gaussian;
        case StructureType::Linear: return gsg::VariogramModelType::Linear;
        case StructureType::Power: return gsg::VariogramModelType::Power;
        case StructureType::Logarithmic: return gsg::VariogramModelType::Logarithmic;
        case StructureType::Quadratic: return gsg::VariogramModelType::Quadratic;
        case StructureType::RationalQuadratic: return gsg::VariogramModelType::RationalQuadratic;
        case StructureType::Wave: return gsg::VariogramModelType::Wave;
        case StructureType::Cubic: return gsg::VariogramModelType::Cubic;
        case StructureType::Pentaspherical: return gsg::VariogramModelType::Pentaspherical;
        case StructureType::HoleEffectCos: return std::nullopt;
    }
    return std::nullopt;
}

struct Section {
    double theta_deg;  // GS angle of the section's major axis, CCW from +X, [0, 180)
    double rho;        // >= 1
    double scale;      // A' = A * scale
};

// Horizontal section of one structure's ellipsoid (see file comment).
Section horizontal_section(const Anisotropy3& a) {
    constexpr double kDeg = std::numbers::pi / 180.0;
    if (a.dip == 0.0 && a.plunge == 0.0) {
        // Closed form, exact in the parameters: major axis at 90° − az.
        const double theta = 90.0 - a.azimuth;
        if (a.anis1 <= 1.0) return {reduce(theta, 180.0), 1.0 / a.anis1, 1.0};
        return {reduce(theta + 90.0, 180.0), a.anis1, a.anis1};
    }
    // R of setrot (rows: major, minor, vertical axes), x and y columns only.
    const double alpha = (90.0 - a.azimuth) * kDeg;
    const double beta = -a.dip * kDeg;
    const double th = a.plunge * kDeg;
    const double sa = std::sin(alpha), ca = std::cos(alpha);
    const double sb = std::sin(beta), cb = std::cos(beta);
    const double st = std::sin(th), ct = std::cos(th);
    // Columns p (x) and q (y) of P = D·R.
    std::array<double, 3> p = {cb * ca, (-ct * sa + st * sb * ca) / a.anis1, (st * sa + ct * sb * ca) / a.anis2};
    std::array<double, 3> q = {cb * sa, (ct * ca + st * sb * sa) / a.anis1, (-st * ca + ct * sb * sa) / a.anis2};
    auto dot = [](const std::array<double, 3>& u, const std::array<double, 3>& v) {
        return u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
    };
    const double alpha2 = dot(p, p), beta2 = dot(q, q), gamma2 = dot(p, q);
    double c = 1.0, s = 0.0;
    if (gamma2 != 0.0) {
        const double zeta = (beta2 - alpha2) / (2.0 * gamma2);
        const double t = (zeta >= 0.0 ? 1.0 : -1.0) / (std::abs(zeta) + std::sqrt(1.0 + zeta * zeta));
        c = 1.0 / std::sqrt(1.0 + t * t);
        s = c * t;
    }
    // Orthogonal columns p' = c p − s q (horizontal direction (c, −s)) and
    // q' = s p + c q (direction (s, c)); their norms are the singular values.
    std::array<double, 3> p1{}, q1{};
    for (std::size_t k = 0; k < 3; ++k) {
        p1[k] = c * p[k] - s * q[k];
        q1[k] = s * p[k] + c * q[k];
    }
    const double s1 = std::sqrt(dot(p1, p1)), s2 = std::sqrt(dot(q1, q1));
    double dir_x, dir_y, smin, smax;
    if (s1 <= s2) {
        dir_x = c, dir_y = -s, smin = s1, smax = s2;
    } else {
        dir_x = s, dir_y = c, smin = s2, smax = s1;
    }
    const double theta = std::atan2(dir_y, dir_x) / kDeg;
    return {reduce(theta, 180.0), smax / smin, 1.0 / smin};
}

}  // namespace

Result<Converted<VariogramModel>> from_gs2d(const gsg::VariogramModel& g) {
    if (auto r = g.validate(); !r)
        return refuse(kInvalidModel, "Gridding Studio model: " + r.error().message);
    Converted<VariogramModel> out;
    auto& m = out.value;
    m.nugget_error = g.nugget_error;
    m.nugget_micro = g.nugget_micro;
    m.vertical_defined = false;
    for (std::size_t i = 0; i < g.components.size(); ++i) {
        const auto& c = g.components[i];
        if (c.type == gsg::VariogramModelType::Nugget) {
            // GS kriging keeps a Nugget component in C(0) like the micro nugget.
            m.nugget_micro += c.scale;
            out.notes.push_back({ConversionNote::Kind::Info,
                                 where(i) + "nugget component added to the micro nugget"});
            continue;
        }
        Structure u;
        u.type = *from_gs_type(c.type);
        u.sill = c.scale;
        u.length = c.range;
        u.power = c.power;
        u.aniso.azimuth = reduce(90.0 - c.anisotropy.angle_degrees, 360.0);
        u.aniso.anis1 = 1.0 / c.anisotropy.ratio;
        u.aniso.anis2 = 1.0;
        m.structures.push_back(u);
    }
    if (auto r = m.validate(); !r) return r.error();
    out.notes.push_back({ConversionNote::Kind::Info, "2D Gridding Studio model: no vertical anisotropy defined"});
    return out;
}

Result<std::vector<ConversionNote>> to_gs2d(const VariogramModel& m, gsg::VariogramModel& out) {
    if (auto r = m.validate(); !r) return r.error();
    for (std::size_t i = 0; i < m.structures.size(); ++i)
        if (!to_gs_type(m.structures[i].type))
            return refuse(kUnsupportedType, where(i) + "Gridding Studio has no " +
                                                std::string(structure_type_name(m.structures[i].type)) + " model");
    std::vector<ConversionNote> notes;
    gsg::VariogramModel g;
    g.nugget_error = m.nugget_error;
    g.nugget_micro = m.nugget_micro;
    bool sectioned = false;
    for (const auto& s : m.structures) {
        const Section sec = horizontal_section(s.aniso);
        gsg::VariogramComponent c;
        c.type = *to_gs_type(s.type);
        c.scale = s.sill;
        c.range = s.length * sec.scale;
        c.power = s.power;
        c.anisotropy.ratio = sec.rho;
        c.anisotropy.angle_degrees = sec.theta_deg;
        g.components.push_back(c);
        sectioned = sectioned || s.aniso.dip != 0.0 || s.aniso.plunge != 0.0;
    }
    if (sectioned)
        notes.push_back({ConversionNote::Kind::Info,
                         "dipping/plunging structures replaced by their horizontal section (exact for dz = 0)"});
    if (auto r = g.validate(); !r)
        return refuse(kInvalidModel, "converted Gridding Studio model is invalid: " + r.error().message);
    out = std::move(g);
    return notes;
}

#else  // gs_gridding headers not available to this build of gw_engines

Result<Converted<VariogramModel>> from_gs2d(const gs::gridding::VariogramModel&) {
    return not_implemented("from_gs2d (gw_engines built without gs_gridding)");
}
Result<std::vector<ConversionNote>> to_gs2d(const VariogramModel&, gs::gridding::VariogramModel&) {
    return not_implemented("to_gs2d (gw_engines built without gs_gridding)");
}

#endif

}  // namespace gw::convention
