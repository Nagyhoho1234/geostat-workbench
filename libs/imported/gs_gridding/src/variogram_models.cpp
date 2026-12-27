// =============================================================================
//  gs_gridding/variogram_models.cpp — Task T-036 implementation.
// =============================================================================

#include "variogram_models.hpp"

#include <cmath>
#include <string>
#include <cstddef>

namespace gs::gridding {

namespace {
constexpr double kPi = 3.141592653589793238462643383279502884;

[[nodiscard]] bool finite_nonneg(double v) noexcept {
    return std::isfinite(v) && v >= 0.0;
}
}  // namespace

bool VariogramComponent::is_valid() const noexcept {
    if (!std::isfinite(scale) || scale < 0.0) return false;
    if (!std::isfinite(anisotropy.ratio) || anisotropy.ratio < 1.0) return false;
    if (!std::isfinite(anisotropy.angle_degrees)) return false;
    if (type == VariogramModelType::Nugget) return true;
    if (!std::isfinite(range) || range <= 0.0) return false;
    if (type == VariogramModelType::Power) {
        if (!std::isfinite(power) || power <= 0.0 || power >= 2.0) return false;
    }
    return true;
}

double anisotropic_distance(const Anisotropy& aniso, double dx, double dy) noexcept {
    const double theta = aniso.angle_degrees * (kPi / 180.0);
    const double c = std::cos(theta);
    const double s = std::sin(theta);
    const double rho = aniso.ratio;
    const double u = c * dx + s * dy;
    const double v = rho * (-s * dx + c * dy);
    return std::hypot(u, v);
}

double anisotropic_lag(const VariogramComponent& component, double dx,
                       double dy) noexcept {
    const double A = component.range;
    if (!(A > 0.0) || !std::isfinite(A)) {
        // Degenerate range: only the distance is meaningful; callers validate.
        return anisotropic_distance(component.anisotropy, dx, dy);
    }
    return anisotropic_distance(component.anisotropy, dx, dy) / A;
}

double evaluate_component_lag(const VariogramComponent& c, double h) noexcept {
    const double C = c.scale;
    if (!(h > 0.0)) {
        // h == 0 (or negative, clamped): all models are 0 at the origin.
        return 0.0;
    }
    switch (c.type) {
        case VariogramModelType::Nugget:
            return C;
        case VariogramModelType::Spherical: {
            if (h >= 1.0) return C;
            return C * (1.5 * h - 0.5 * h * h * h);
        }
        case VariogramModelType::Exponential:
            return C * (1.0 - std::exp(-h));
        case VariogramModelType::Gaussian:
            return C * (1.0 - std::exp(-h * h));
        case VariogramModelType::Linear:
            // S * h_aniso with S = C / A  =>  (C / A) * (h * A) = C * h.
            return C * h;
        case VariogramModelType::Power:
            return C * std::pow(h, c.power);
        case VariogramModelType::Logarithmic:
            // C * ln(h_aniso / A + 1) = C * ln(h + 1).
            return C * std::log(h + 1.0);
        case VariogramModelType::Quadratic: {
            if (h >= 1.0) return C;
            return C * (2.0 * h - h * h);
        }
        case VariogramModelType::RationalQuadratic: {
            const double h2 = h * h;
            return C * (h2 / (1.0 + h2));
        }
        case VariogramModelType::Wave: {
            // C * (1 - sin(h)/h), 0 at h = 0.
            return C * (1.0 - std::sin(h) / h);
        }
        case VariogramModelType::Cubic: {
            if (h >= 1.0) return C;
            const double h2 = h * h;
            return C * h2 * (7.0 - 8.75 * h + 3.5 * h2 * h - 0.75 * h2 * h2 * h);
        }
        case VariogramModelType::Pentaspherical: {
            if (h >= 1.0) return C;
            const double h3 = h * h * h;
            const double h5 = h3 * h * h;
            return C * (1.875 * h - 1.25 * h3 + 0.375 * h5);
        }
    }
    return 0.0;
}

double evaluate_component(const VariogramComponent& component, double dx,
                          double dy) noexcept {
    const double h = anisotropic_lag(component, dx, dy);
    // For Nugget the lag is irrelevant beyond h == 0 vs h > 0, and a
    // degenerate range must not swallow the indicator; check raw distance.
    if (component.type == VariogramModelType::Nugget) {
        const double d = anisotropic_distance(component.anisotropy, dx, dy);
        return d > 0.0 ? component.scale : 0.0;
    }
    return evaluate_component_lag(component, h);
}

double VariogramModel::total_sill() const noexcept {
    double s = nugget();
    for (const auto& c : components) {
        if (is_transition_model(c.type)) s += c.scale;
    }
    return s;
}

double VariogramModel::covariance_c0() const noexcept {
    double s = total_sill();
    for (const auto& c : components) {
        if (c.type == VariogramModelType::Nugget) s += c.scale;
    }
    return s;
}

bool VariogramModel::has_unbounded_component() const noexcept {
    for (const auto& c : components) {
        if (c.type == VariogramModelType::Linear || c.type == VariogramModelType::Power ||
            c.type == VariogramModelType::Logarithmic) {
            return true;
        }
    }
    return false;
}

double VariogramModel::evaluate(double dx, double dy) const noexcept {
    double g = 0.0;
    if ((dx != 0.0 || dy != 0.0) && nugget() != 0.0) {
        g += nugget();
    }
    for (const auto& c : components) g += evaluate_component(c, dx, dy);
    return g;
}

double VariogramModel::evaluate_isotropic(double r) const noexcept {
    return evaluate(std::abs(r), 0.0);
}

gs::core::Result<void> VariogramModel::validate() const {
    using gs::core::ErrorCode;
    if (!finite_nonneg(nugget_error))
        return gs::core::make_unexpected(ErrorCode::InvalidArgument,
                                         "VariogramModel: nugget_error must be finite and >= 0");
    if (!finite_nonneg(nugget_micro))
        return gs::core::make_unexpected(ErrorCode::InvalidArgument,
                                         "VariogramModel: nugget_micro must be finite and >= 0");
    for (std::size_t i = 0; i < components.size(); ++i) {
        const auto& c = components[i];
        if (!c.is_valid()) {
            return gs::core::make_unexpected(
                ErrorCode::InvalidArgument,
                "VariogramModel: invalid component " + std::to_string(i));
        }
    }
    return gs::core::ok_result();
}

}  // namespace gs::gridding
