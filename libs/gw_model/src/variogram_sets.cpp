// Coregionalization model: positive semi-definiteness of the linear model of
// coregionalization (docs/plan.md §3.4.4). Reported, never auto-fixed.
#include "gw/model/convention/convert.hpp"
#include "gw/model/number_text.hpp"
#include "gw/model/variogram.hpp"
#include "variogram_detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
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
// Anisotropy metric M = Rᵀ·diag(1, 1/anis1², 1/anis2²)·R: the quadratic form of
// the reduced distance. Two structures with the same M have the same γ(h).
detail::Mat3 anisotropy_metric(const Anisotropy3& a) {
    const detail::Mat3 r = detail::setrot_rotation(a.azimuth, a.dip, a.plunge);
    const double f[3] = {1.0, 1.0 / (a.anis1 * a.anis1), 1.0 / (a.anis2 * a.anis2)};
    detail::Mat3 m{};
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t k = 0; k < 3; ++k) m[i][j] += r[k][i] * f[k] * r[k][j];
    return m;
}
bool same_basic_structure(const Structure& a, const Structure& b) {
    if (a.type != b.type) return false;
    if (!close(a.length, b.length)) return false;
    if (a.type == StructureType::Power && !close(a.power, b.power)) return false;
    if (close_angle(a.aniso.azimuth, b.aniso.azimuth) && close_angle(a.aniso.dip, b.aniso.dip) &&
        close_angle(a.aniso.plunge, b.aniso.plunge) && close(a.aniso.anis1, b.aniso.anis1) &&
        close(a.aniso.anis2, b.aniso.anis2))
        return true;
    // N-73: angles do not matter where the ellipsoid is round (anis1 = anis2 = 1 at
    // any azimuth). Compare the anisotropy metrics instead of the raw angles.
    if (!(a.aniso.anis1 > 0.0 && a.aniso.anis2 > 0.0 && b.aniso.anis1 > 0.0 && b.aniso.anis2 > 0.0)) return false;
    const auto ma = anisotropy_metric(a.aniso), mb = anisotropy_metric(b.aniso);
    double scale = 0.0;
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) scale = std::max({scale, std::abs(ma[i][j]), std::abs(mb[i][j])});
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            if (std::abs(ma[i][j] - mb[i][j]) > 1e-9 * std::max(scale, 1.0)) return false;
    return true;
}

// Eigen-decomposition of a symmetric matrix by cyclic Jacobi rotations:
// eigenvalues in ev, eigenvectors in the columns of v.
void symmetric_eigen(std::vector<std::vector<double>> a, std::vector<double>& ev,
                     std::vector<std::vector<double>>& v) {
    const std::size_t n = a.size();
    v.assign(n, std::vector<double>(n, 0.0));
    for (std::size_t i = 0; i < n; ++i) v[i][i] = 1.0;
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
                for (std::size_t k = 0; k < n; ++k) {  // eigenvectors
                    const double vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - s * vkq;
                    v[k][q] = s * vkp + c * vkq;
                }
            }
        }
    }
    ev.resize(n);
    for (std::size_t i = 0; i < n; ++i) ev[i] = a[i][i];
}

using Matrix = std::vector<std::vector<double>>;

Error layout_error(std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, convention::kLmcLayout, std::move(msg));
}

// Parameter checks: direct members as ordinary models; cross members may
// carry negative sills and nuggets. The layout must be valid.
Result<void> check_member_parameters(const CoregionalizationModel& c) {
    const std::size_t n = c.size();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i; j < n; ++j) {
            const auto& m = *c.member(i, j);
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
    return {};
}

}  // namespace

double smallest_eigenvalue(const Matrix& b) {
    if (b.empty()) return std::numeric_limits<double>::infinity();
    std::vector<double> ev;
    Matrix v;
    symmetric_eigen(b, ev, v);
    return *std::min_element(ev.begin(), ev.end());
}

Matrix nearest_psd(const Matrix& b) {
    const std::size_t n = b.size();
    if (n == 0) return {};
    Matrix sym = b;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) sym[i][j] = sym[j][i] = 0.5 * (b[i][j] + b[j][i]);
    std::vector<double> ev;
    Matrix v;
    symmetric_eigen(sym, ev, v);
    Matrix out(n, std::vector<double>(n, 0.0));
    for (std::size_t k = 0; k < n; ++k) {
        const double l = std::max(ev[k], 0.0);
        if (l == 0.0) continue;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j) out[i][j] += l * v[i][k] * v[j][k];
    }
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) out[i][j] = out[j][i] = 0.5 * (out[i][j] + out[j][i]);
    return out;
}

const VariogramModel* CoregionalizationModel::member(std::size_t i, std::size_t j) const noexcept {
    const std::size_t n = models.size();
    if (i >= n || j >= n) return nullptr;
    if (i > j) std::swap(i, j);
    if (models[i].size() == n) return &models[i][j];
    if (models[i].size() == n - i) return &models[i][j - i];
    return nullptr;
}

Result<LmcMatrices> CoregionalizationModel::matrices() const {
    const std::size_t n = models.size();
    if (n == 0) return layout_error("coregionalization model has no variables");
    if (!variables.empty() && variables.size() != n) return layout_error("variables and models differ in size");
    bool full = true, packed = true;
    for (std::size_t i = 0; i < n; ++i) {
        full = full && models[i].size() == n;
        packed = packed && models[i].size() == n - i;
    }
    if (!full && !packed) return layout_error("models must be n×n or the packed upper triangle");

    LmcMatrices out;
    auto zero = [n] { return Matrix(n, std::vector<double>(n, 0.0)); };
    out.nugget_micro = zero();
    out.nugget_error = zero();
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i; j < n; ++j) {
            const auto& m = *member(i, j);
            out.nugget_micro[i][j] = out.nugget_micro[j][i] = m.nugget_micro;
            out.nugget_error[i][j] = out.nugget_error[j][i] = m.nugget_error;
            out.vertical_defined = out.vertical_defined && m.vertical_defined;
            for (const auto& s : m.structures) {
                std::size_t k = 0;
                while (k < out.basic.size() && !same_basic_structure(out.basic[k], s)) ++k;
                if (k == out.basic.size()) {
                    Structure shape = s;
                    shape.sill = 0.0;
                    out.basic.push_back(shape);
                    out.sills.push_back(zero());
                }
                out.sills[k][i][j] += s.sill;
                if (i != j) out.sills[k][j][i] += s.sill;
            }
        }
    }
    return out;
}

CoregionalizationModel CoregionalizationModel::from_matrices(std::vector<std::string> vars, const LmcMatrices& m) {
    CoregionalizationModel c;
    c.variables = std::move(vars);
    const std::size_t n = m.nugget_micro.size();
    c.models.assign(n, std::vector<VariogramModel>(n));
    auto at = [](const Matrix& b, std::size_t i, std::size_t j) {
        return i < b.size() && j < b[i].size() ? b[i][j] : 0.0;
    };
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            VariogramModel& vm = c.models[i][j];
            vm.nugget_micro = at(m.nugget_micro, i, j);
            vm.nugget_error = at(m.nugget_error, i, j);
            vm.vertical_defined = m.vertical_defined;
            for (std::size_t k = 0; k < m.basic.size(); ++k) {
                Structure s = m.basic[k];
                s.sill = k < m.sills.size() ? at(m.sills[k], i, j) : 0.0;
                vm.structures.push_back(s);
            }
        }
    }
    return c;
}

Result<void> CoregionalizationModel::check_positive_semidefinite() const {
    const std::size_t n = models.size();
    if (n == 0) return invalid("coregionalization model has no variables");
    if (!variables.empty() && variables.size() != n)
        return invalid("variables and models differ in size");
    auto mats = matrices();
    if (!mats) return invalid(std::string(mats.error().message));

    if (auto r = check_member_parameters(*this); !r) return r;

    auto check = [&](const Matrix& b, const std::string& what) -> Result<void> {
        double scale = 0.0;
        for (const auto& row : b)
            for (double v : row) scale = std::max(scale, std::abs(v));
        const double lo = smallest_eigenvalue(b);
        if (lo < -1e-10 * std::max(scale, 1e-300)) {
            return make_gw_error(ErrorCode::InvalidArgument, convention::kLmcNotPsd,
                                 what + " coefficient matrix is not positive semi-definite (smallest eigenvalue " +
                                     text::format_number(lo, 6) + ")");
        }
        return {};
    };
    if (auto r = check(mats->nugget_micro, "micro nugget"); !r) return r;
    if (auto r = check(mats->nugget_error, "error nugget"); !r) return r;
    for (std::size_t k = 0; k < mats->basic.size(); ++k) {
        const std::string what = "structure " + std::to_string(k) + " (" +
                                 std::string(structure_type_name(mats->basic[k].type)) + ", A = " +
                                 std::to_string(mats->basic[k].length) + ")";
        if (auto r = check(mats->sills[k], what); !r) return r;
    }
    return {};
}

Result<void> CoregionalizationModel::validate() const {
    const std::size_t n = models.size();
    if (n == 0) return layout_error("coregionalization model has no variables");
    if (variables.size() != n)
        return layout_error("the model has " + std::to_string(n) + " variables but " +
                            std::to_string(variables.size()) + " names");
    for (std::size_t i = 0; i < n; ++i) {
        if (variables[i].empty()) return layout_error("variable " + std::to_string(i + 1) + " has no name");
        for (std::size_t j = 0; j < i; ++j)
            if (variables[i] == variables[j]) return layout_error("variable '" + variables[i] + "' appears twice");
    }
    auto mats = matrices();
    if (!mats) return mats.error();
    if (auto r = check_member_parameters(*this); !r) return r;
    // Same basic structures: a structure with a non-zero cross sill must be in
    // both direct members (a zero direct sill there makes the 2x2 minor
    // [[0, b], [b, b_jj]] indefinite; reported here with the names).
    for (std::size_t k = 0; k < mats->basic.size(); ++k) {
        const auto& b = mats->sills[k];
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i + 1; j < n; ++j) {
                if (b[i][j] == 0.0) continue;
                for (std::size_t d : {i, j})
                    if (b[d][d] == 0.0)
                        return make_gw_error(
                            ErrorCode::InvalidArgument, convention::kLmcStructures,
                            "the cross model " + variables[i] + "/" + variables[j] + " uses structure " +
                                std::to_string(k) + " (" + std::string(structure_type_name(mats->basic[k].type)) +
                                ", A = " + text::format_number(mats->basic[k].length, 6) +
                                "), which the direct model of " + variables[d] +
                                " does not have: every member of an LMC uses the same basic structures");
            }
    }
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            if (mats->nugget_micro[i][j] != 0.0 && (mats->nugget_micro[i][i] == 0.0 || mats->nugget_micro[j][j] == 0.0))
                return make_gw_error(ErrorCode::InvalidArgument, convention::kLmcStructures,
                                     "the cross model " + variables[i] + "/" + variables[j] +
                                         " has a nugget that a direct model does not have");
        }
    return check_positive_semidefinite();
}

}  // namespace gw
