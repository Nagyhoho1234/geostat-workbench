// Cached evaluator of the unified variogram model (see covariance.hpp). The
// expressions and their operation order follow gw_model's variogram.cpp so
// that gamma() is bit-identical to VariogramModel::gamma.
#include "gw/estim/covariance.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gw::estim {

namespace {

// f_type(h) with partial sill c (same algebraic forms as gw_model / Gridding Studio).
inline double component(StructureType type, double c, double p, double h) noexcept {
    if (std::isnan(h)) return h;   // N-74, as gw_model
    if (!(h > 0.0)) return 0.0;
    switch (type) {
        case StructureType::Spherical: return h >= 1.0 ? c : c * (1.5 * h - 0.5 * h * h * h);
        case StructureType::Exponential: return c * (1.0 - std::exp(-h));
        case StructureType::Gaussian: return c * (1.0 - std::exp(-h * h));
        case StructureType::Linear: return c * h;
        case StructureType::Power: return c * std::pow(h, p);
        case StructureType::Logarithmic: return c * std::log(h + 1.0);
        case StructureType::Quadratic: return h >= 1.0 ? c : c * (2.0 * h - h * h);
        case StructureType::RationalQuadratic: {
            const double h2 = h * h;
            return c * h2 / (1.0 + h2);
        }
        case StructureType::Wave: return c * (1.0 - std::sin(h) / h);
        case StructureType::Cubic: {
            if (h >= 1.0) return c;
            const double h2 = h * h;
            return c * h2 * (7.0 - 8.75 * h + 3.5 * h2 * h - 0.75 * h2 * h2 * h);
        }
        case StructureType::Pentaspherical: {
            if (h >= 1.0) return c;
            const double h3 = h * h * h;
            return c * (1.875 * h - 1.25 * h3 + 0.375 * h3 * h * h);
        }
        case StructureType::HoleEffectCos: return c * (1.0 - std::cos(std::numbers::pi * h));
    }
    return 0.0;
}

}  // namespace

std::array<std::array<double, 3>, 3> setrot_rotation(double azimuth_deg, double dip_deg,
                                                     double plunge_deg) noexcept {
    constexpr double kDeg = std::numbers::pi / 180.0;
    const double alpha = (90.0 - azimuth_deg) * kDeg;
    const double beta = -dip_deg * kDeg;
    const double theta = plunge_deg * kDeg;
    const double sa = std::sin(alpha), ca = std::cos(alpha);
    const double sb = std::sin(beta), cb = std::cos(beta);
    const double st = std::sin(theta), ct = std::cos(theta);
    std::array<std::array<double, 3>, 3> r{};
    r[0] = {cb * ca, cb * sa, -sb};
    r[1] = {-ct * sa + st * sb * ca, ct * ca + st * sb * sa, st * cb};
    r[2] = {st * sa + ct * sb * ca, -st * ca + ct * sb * sa, ct * cb};
    return r;
}

Result<CovarianceModel> CovarianceModel::create(const VariogramModel& model, double pseudo_sill_extent) {
    if (auto v = model.validate(); !v) return v.error();
    if (!std::isfinite(model.nugget_error) || model.nugget_error < 0.0 || !std::isfinite(model.nugget_micro) ||
        model.nugget_micro < 0.0)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.convert.invalid_model", "nuggets must be finite and >= 0");
    CovarianceModel c;
    c.nugget_error_ = model.nugget_error;
    c.nugget_micro_ = model.nugget_micro;
    c.bounded_ = model.bounded();
    for (const auto& s : model.structures) {
        Item it;
        it.type = s.type;
        it.sill = s.sill;
        it.length = s.length;
        it.power = s.power;
        it.anis1 = s.aniso.anis1;
        it.anis2 = s.aniso.anis2;
        it.r = setrot_rotation(s.aniso.azimuth, s.aniso.dip, s.aniso.plunge);
        c.items_.push_back(it);
    }
    if (c.bounded_) {
        c.c0_ = model.total_sill();
    } else {
        // Generalized covariance K - gamma: K only needs to dominate gamma over
        // the neighbourhood for conditioning; its value cancels in OK/KT.
        const double e = std::max(pseudo_sill_extent, 1e-12);
        double k = 0.0;
        for (const auto& d : {std::array<double, 3>{e, 0, 0}, {0, e, 0}, {0, 0, e}, {e, e, e}})
            k = std::max(k, c.gamma(d[0], d[1], d[2]));
        c.c0_ = k > 0.0 ? k : 1.0;
    }
    return c;
}

double CovarianceModel::gamma(double dx, double dy, double dz) const noexcept {
    if (dx == 0.0 && dy == 0.0 && dz == 0.0) return 0.0;
    double g = nugget_error_ + nugget_micro_;
    for (const auto& s : items_) {
        const auto& r = s.r;
        const double u = r[0][0] * dx + r[0][1] * dy + r[0][2] * dz;
        const double v = (r[1][0] * dx + r[1][1] * dy + r[1][2] * dz) / s.anis1;
        const double w = (r[2][0] * dx + r[2][1] * dy + r[2][2] * dz) / s.anis2;
        g += component(s.type, s.sill, s.power, std::sqrt(u * u + v * v + w * w) / s.length);
    }
    return g;
}

}  // namespace gw::estim
