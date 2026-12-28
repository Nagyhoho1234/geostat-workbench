// Coregionalization model: positive semi-definiteness of the linear model of
// coregionalization (docs/plan.md §3.4.4). Reported, never auto-fixed.
#include "gw/model/convention/convert.hpp"
#include "gw/model/variogram.hpp"
#include "variogram_detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace gw {
namespace {

Error invalid(std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, convention::kInvalidModel, std::move(msg));
}

// Relative closeness used to decide that two structures are the same basic
// structure of the LMC (same type, length, exponent and anisotropy).
bool close(double a, double b) {
    return std::abs(a - b) <= 1e-9 * std::max({1.0, std::abs(a), std::abs(b)});
}
bool close_angle(double a, double b) {
    double d = std::fmod(std::abs(a - b), 360.0);
    d = std::min(d, 360.0 - d);
    return d <= 1e-9;
}
// N-73: two structures have the same anisotropy when their distance metrics
// M = Rᵀ·diag(1, 1/anis1², 1/anis2²)·R agree, not their raw angles: the
// azimuth of an isotropic structure means nothing.
detail::Mat3 metric(const Structure& s) {
    const auto r = detail::setrot_rotation(s.aniso.azimuth, s.aniso.dip, s.aniso.plunge);
    const double w[3] = {1.0, 1.0 / (s.aniso.anis1 * s.aniso.anis1), 1.0 / (s.aniso.anis2 * s.aniso.anis2)};
    detail::Mat3 m{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) m[i][j] += r[k][i] * w[k] * r[k][j];
    return m;
}
bool same_anisotropy(const Structure& a, const Structure& b) {
    if (close_angle(a.aniso.azimuth, b.aniso.azimuth) && close_angle(a.aniso.dip, b.aniso.dip) &&
        close_angle(a.aniso.plunge, b.aniso.plunge) && close(a.aniso.anis1, b.aniso.anis1) &&
        close(a.aniso.anis2, b.aniso.anis2))
        return true;
    const auto ma = metric(a), mb = metric(b);
    double scale = 0.0;
    for (int i = 0; i < 3; ++i) scale = std::max({scale, std::abs(ma[i][i]), std::abs(mb[i][i])});
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (std::abs(ma[i][j] - mb[i][j]) > 1e-9 * std::max(1.0, scale)) return false;
    return true;
}
bool same_basic_structure(const Structure& a, const Structure& b) {
    if (a.type != b.type) return false;
    if (!close(a.length, b.length)) return false;
    if (a.type == StructureType::Power && !close(a.power, b.power)) return false;
    return same_anisotropy(a, b);
}

// Eigenvalues of a symmetric matrix by cyclic Jacobi rotations.
std::vector<double> symmetric_eigenvalues(std::vector<std::vector<double>> a) {
    const std::size_t n = a.size();
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0.0;
        for (std::size_t p = 0; p < n; ++p)
            for (std::size_t q = p + 1; q < n; ++q) off += a[p][q] * a[p][q];
        if (off < 1e-300) break;
        for (std::size_t p = 0; p < n; ++p) {
            for (std::size_t q = p + 1; q < n; ++q) {
                if (a[p][q] == 0.0) continue;
                const double zeta = (a[q][q] - a[p][p]) / (2.0 * a[p][q]);
                const double t = (zeta >= 0 ? 1.0 : -1.0) / (std::abs(zeta) + std::sqrt(1.0 + zeta * zeta));
                const double c = 1.0 / std::sqrt(1.0 + t * t), s = c * t;
                for (std::size_t k = 0; k < n; ++k) {  // columns p, q
                    const double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - s * akq;
                    a[k][q] = s * akp + c * akq;
                }
                for (std::size_t k = 0; k < n; ++k) {  // rows p, q
                    const double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - s * aqk;
                    a[q][k] = s * apk + c * aqk;
                }
            }
        }
    }
    std::vector<double> ev(n);
    for (std::size_t i = 0; i < n; ++i) ev[i] = a[i][i];
    return ev;
}

}  // namespace

Result<void> CoregionalizationModel::check_positive_semidefinite() const {
    const std::size_t n = models.size();
    if (n == 0) return invalid("coregionalization model has no variables");
    if (!variables.empty() && variables.size() != n)
        return invalid("variables and models differ in size");

    // Accept a full n×n layout (only i <= j is read) or the packed upper
    // triangle (row i holds n - i models, j = i + k).
    bool full = true, packed = true;
    for (std::size_t i = 0; i < n; ++i) {
        full = full && models[i].size() == n;
        packed = packed && models[i].size() == n - i;
    }
    if (!full && !packed) return invalid("models must be n×n or the packed upper triangle");
    auto member = [&](std::size_t i, std::size_t j) -> const VariogramModel& {
        if (i > j) std::swap(i, j);
        return full ? models[i][j] : models[i][j - i];
    };

    // Parameter checks: direct members as ordinary models; cross members may
    // carry negative sills and nuggets.
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i; j < n; ++j) {
            const auto& m = member(i, j);
            const std::string where = "member (" + std::to_string(i) + "," + std::to_string(j) + ") ";
            if (i == j) {
                if (auto r = m.validate(); !r)
                    return invalid(where + std::string(r.error().message));
            } else {
                if (!std::isfinite(m.nugget_error) || !std::isfinite(m.nugget_micro))
                    return invalid(where + "nuggets must be finite");
                for (std::size_t k = 0; k < m.structures.size(); ++k)
                    if (auto r = detail::validate_structure(m.structures[k], k, true); !r)
                        return invalid(where + std::string(r.error().message));
            }
        }
    }

    // Collect the basic structures and the coefficient matrix of each.
    std::vector<Structure> basic;
    std::vector<std::vector<std::vector<double>>> coef;  // per basic structure: n×n
    auto zero = [n] { return std::vector<std::vector<double>>(n, std::vector<double>(n, 0.0)); };
    auto add = [&](const Structure& s, std::size_t i, std::size_t j) {
        std::size_t k = 0;
        while (k < basic.size() && !same_basic_structure(basic[k], s)) ++k;
        if (k == basic.size()) {
            basic.push_back(s);
            coef.push_back(zero());
        }
        coef[k][i][j] += s.sill;
        if (i != j) coef[k][j][i] += s.sill;
    };
    auto micro = zero(), error = zero();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i; j < n; ++j) {
            const auto& m = member(i, j);
            micro[i][j] = micro[j][i] = m.nugget_micro;
            error[i][j] = error[j][i] = m.nugget_error;
            for (const auto& s : m.structures) add(s, i, j);
        }
    }

    auto check = [&](const std::vector<std::vector<double>>& b, const std::string& what) -> Result<void> {
        double scale = 0.0;
        for (const auto& row : b)
            for (double v : row) scale = std::max(scale, std::abs(v));
        const auto ev = symmetric_eigenvalues(b);
        const double lo = *std::min_element(ev.begin(), ev.end());
        if (lo < -1e-10 * std::max(scale, 1e-300)) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.6g", lo);
            return make_gw_error(ErrorCode::InvalidArgument, convention::kLmcNotPsd,
                                 what + " coefficient matrix is not positive semi-definite (smallest eigenvalue " +
                                     buf + ")");
        }
        return {};
    };
    if (auto r = check(micro, "micro nugget"); !r) return r;
    if (auto r = check(error, "error nugget"); !r) return r;
    for (std::size_t k = 0; k < basic.size(); ++k) {
        const std::string what = "structure " + std::to_string(k) + " (" +
                                 std::string(structure_type_name(basic[k].type)) + ", A = " +
                                 std::to_string(basic[k].length) + ")";
        if (auto r = check(coef[k], what); !r) return r;
    }
    return {};
}

}  // namespace gw
