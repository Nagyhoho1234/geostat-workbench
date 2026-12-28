// Anisotropic neighbourhood search with octants (see search.hpp). Written from
// the GSLIB method description (kt3d/srchsupr semantics); no Fortran is
// translated.
#include "gw/estim/search.hpp"

#include "gw/estim/covariance.hpp"
#include "gslib_order.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::estim {

namespace {

inline bool neighbor_less(const Neighbor& a, const Neighbor& b) noexcept {
    return a.sqdist < b.sqdist || (a.sqdist == b.sqdist && a.index < b.index);
}

// GSLIB octant of a separation (dx, dy, dz) = datum − target, unrotated frame.
inline int octant(double dx, double dy, double dz) noexcept {
    int iq;
    if (dz < 0.0) {
        iq = 7;
        if (dx <= 0.0 && dy > 0.0) iq = 4;
        if (dx > 0.0 && dy >= 0.0) iq = 5;
        if (dx < 0.0 && dy <= 0.0) iq = 6;
    } else {
        iq = 3;
        if (dx <= 0.0 && dy > 0.0) iq = 0;
        if (dx > 0.0 && dy >= 0.0) iq = 1;
        if (dx < 0.0 && dy <= 0.0) iq = 2;
    }
    return iq;
}

}  // namespace

Result<NeighborSearch> NeighborSearch::create(std::span<const double> x, std::span<const double> y,
                                              std::span<const double> z, const engines::SearchParams& p,
                                              TieOrder order, const GridDef* superblock_grid) {
    if (x.size() != y.size() || x.size() != z.size())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search", "coordinate arrays differ in size");
    if (x.size() >= std::numeric_limits<std::uint32_t>::max())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search", "too many data");
    for (double r : p.radii)
        if (!(r > 0.0) || std::isnan(r))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search", "search radii must be > 0");
    if (p.max_data < 1)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search", "max_data must be >= 1");
    for (double a : p.angles)
        if (!std::isfinite(a))
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search", "search angles must be finite");

    NeighborSearch s;
    s.x_.assign(x.begin(), x.end());
    s.y_.assign(y.begin(), y.end());
    s.z_.assign(z.begin(), z.end());
    s.max_data_ = p.max_data;
    s.max_per_octant_ = std::max(0, p.max_per_octant);

    const double rmaj = p.radii[0];
    s.unlimited_ = rmaj >= kUnlimitedRadius;
    // Unlimited major radius: every datum is a candidate. The metric still
    // orders them anisotropically (finite minor/vertical radii relative to an
    // unlimited major one would be degenerate, so the metric is isotropic then).
    const auto r = setrot_rotation(p.angles[0], p.angles[1], p.angles[2]);
    std::array<double, 3> fac{1.0, 1.0, 1.0};
    if (!s.unlimited_) {
        fac[1] = p.radii[1] >= kUnlimitedRadius ? 0.0 : rmaj / p.radii[1];
        fac[2] = p.radii[2] >= kUnlimitedRadius ? 0.0 : rmaj / p.radii[2];
    }
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) s.m_[i][j] = r[i][j] * fac[i];
    s.radsqd_ = rmaj * rmaj;

    // Few data: a linear scan (bin_start_ stays empty) is as fast as the bins.
    if (!s.unlimited_ && s.x_.size() > 64) {
        // Axis-aligned bounding box of the ellipsoid: semi-axis k has length
        // radii[k] along row k of R (an unlimited minor/vertical radius makes
        // the box unlimited along the axes it touches).
        for (std::size_t a = 0; a < 3; ++a) {
            double e2 = 0.0;
            for (std::size_t k = 0; k < 3; ++k) {
                const double rk = std::min(p.radii[k], 1e30);
                e2 += (rk * r[k][a]) * (rk * r[k][a]);
            }
            s.half_extent_[a] = std::sqrt(e2);
        }
        // Bin grid over the data, about 4 data per bin.
        std::array<double, 3> lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
                                 std::numeric_limits<double>::max()};
        std::array<double, 3> hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(),
                                 std::numeric_limits<double>::lowest()};
        for (std::size_t i = 0; i < s.x_.size(); ++i) {
            const double c[3] = {s.x_[i], s.y_[i], s.z_[i]};
            for (std::size_t a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], c[a]);
                hi[a] = std::max(hi[a], c[a]);
            }
        }
        const double n = static_cast<double>(s.x_.size());
        std::array<double, 3> ext{};
        int dims = 0;
        for (std::size_t a = 0; a < 3; ++a) {
            ext[a] = hi[a] - lo[a];
            if (ext[a] > 0.0) ++dims;
        }
        const double target_bins = std::max(1.0, n / 4.0);
        double vol = 1.0;
        for (std::size_t a = 0; a < 3; ++a)
            if (ext[a] > 0.0) vol *= ext[a];
        const double cell = dims > 0 ? std::pow(vol / target_bins, 1.0 / dims) : 1.0;
        for (std::size_t a = 0; a < 3; ++a) {
            std::int64_t nb = 1;
            if (ext[a] > 0.0 && cell > 0.0)
                nb = std::clamp<std::int64_t>(static_cast<std::int64_t>(std::ceil(ext[a] / cell)), 1, 512);
            s.nb_[a] = nb;
            s.bmin_[a] = lo[a];
            s.bsiz_[a] = ext[a] > 0.0 ? ext[a] / static_cast<double>(nb) : 1.0;
        }
        const std::int64_t nbins = s.nb_[0] * s.nb_[1] * s.nb_[2];
        std::vector<std::int64_t> bin_of(s.x_.size());
        s.bin_start_.assign(static_cast<std::size_t>(nbins) + 1, 0);
        for (std::size_t i = 0; i < s.x_.size(); ++i) {
            const double c[3] = {s.x_[i], s.y_[i], s.z_[i]};
            std::int64_t b[3];
            for (std::size_t a = 0; a < 3; ++a)
                b[a] = std::clamp<std::int64_t>(static_cast<std::int64_t>((c[a] - s.bmin_[a]) / s.bsiz_[a]), 0,
                                                s.nb_[a] - 1);
            bin_of[i] = b[0] + s.nb_[0] * (b[1] + s.nb_[1] * b[2]);
            ++s.bin_start_[static_cast<std::size_t>(bin_of[i]) + 1];
        }
        for (std::size_t b = 1; b < s.bin_start_.size(); ++b) s.bin_start_[b] += s.bin_start_[b - 1];
        s.bin_items_.resize(s.x_.size());
        std::vector<std::uint32_t> fill(s.bin_start_.begin(), s.bin_start_.end() - 1);
        for (std::size_t i = 0; i < s.x_.size(); ++i)
            s.bin_items_[fill[static_cast<std::size_t>(bin_of[i])]++] = static_cast<std::uint32_t>(i);
    }
    if (order == TieOrder::GslibKt3d) {
        if (!superblock_grid)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.estim.invalid_search",
                                 "GSLIB kt3d ordering needs the super-block grid");
        s.gslib_ = detail::GslibOrder::kt3d(x, y, z, p, *superblock_grid);
    } else if (order == TieOrder::GslibKb2d) {
        s.gslib_ = detail::GslibOrder::kb2d(x, y, p);
    }
    if (s.gslib_) {
        // Gather a little beyond the radius: GSLIB's single-precision test decides.
        s.radsqd_ *= 1.001;
        if (order == TieOrder::GslibKb2d) {
            // kb2d's search is isotropic in x/y.
            for (auto& row : s.m_) row = {0.0, 0.0, 0.0};
            s.m_[0][0] = s.m_[1][1] = 1.0;
            s.unlimited_ = rmaj >= kUnlimitedRadius;
            for (std::size_t a = 0; a < 3; ++a) s.half_extent_[a] = a < 2 ? rmaj : 1e30;
        }
        for (auto& e : s.half_extent_) e *= 1.001;
    }
    return s;
}

double NeighborSearch::sqdist(double dx, double dy, double dz) const noexcept {
    const auto& m = m_;
    const double a = m[0][0] * dx + m[0][1] * dy + m[0][2] * dz;
    const double b = m[1][0] * dx + m[1][1] * dy + m[1][2] * dz;
    const double c = m[2][0] * dx + m[2][1] * dy + m[2][2] * dz;
    return a * a + b * b + c * c;
}

void NeighborSearch::gather_all(double x0, double y0, double z0, Scratch& sc, double exclude_tol) const {
    for (std::size_t i = 0; i < x_.size(); ++i) {
        const double dx = x_[i] - x0, dy = y_[i] - y0, dz = z_[i] - z0;
        if (exclude_tol >= 0.0 && std::abs(dx) + std::abs(dy) + std::abs(dz) <= exclude_tol) continue;
        const double h = sqdist(dx, dy, dz);
        if (!unlimited_ && h > radsqd_) continue;
        sc.candidates.push_back({i, h});
    }
}

void NeighborSearch::gather_bins(double x0, double y0, double z0, Scratch& sc, double exclude_tol) const {
    const double c[3] = {x0, y0, z0};
    std::int64_t b0[3], b1[3];
    for (std::size_t a = 0; a < 3; ++a) {
        const double lo = (c[a] - half_extent_[a] - bmin_[a]) / bsiz_[a];
        const double hi = (c[a] + half_extent_[a] - bmin_[a]) / bsiz_[a];
        if (hi < 0.0 || lo > static_cast<double>(nb_[a])) return;   // the box misses the data
        // Clamp in double before the cast: an "unlimited" axis (radius ~1e21) overflows int64 (N-2).
        const double top = static_cast<double>(nb_[a] - 1);
        b0[a] = static_cast<std::int64_t>(std::clamp(std::floor(lo), 0.0, top));
        b1[a] = static_cast<std::int64_t>(std::clamp(std::floor(hi), 0.0, top));
    }
    for (std::int64_t k = b0[2]; k <= b1[2]; ++k)
        for (std::int64_t j = b0[1]; j <= b1[1]; ++j)
            for (std::int64_t i = b0[0]; i <= b1[0]; ++i) {
                const auto b = static_cast<std::size_t>(i + nb_[0] * (j + nb_[1] * k));
                for (std::uint32_t p = bin_start_[b]; p < bin_start_[b + 1]; ++p) {
                    const std::size_t d = bin_items_[p];
                    const double dx = x_[d] - x0, dy = y_[d] - y0, dz = z_[d] - z0;
                    if (exclude_tol >= 0.0 && std::abs(dx) + std::abs(dy) + std::abs(dz) <= exclude_tol) continue;
                    const double h = sqdist(dx, dy, dz);
                    if (h > radsqd_) continue;
                    sc.candidates.push_back({d, h});
                }
            }
}

std::size_t NeighborSearch::find(double x0, double y0, double z0, std::vector<Neighbor>& out, Scratch& sc,
                                 double exclude_tol) const {
    out.clear();
    sc.candidates.clear();
    // kt3d applies the cross-validation exclusion after its octant selection.
    const double gather_tol = gslib_ ? -1.0 : exclude_tol;
    if (unlimited_ || bin_start_.empty())
        gather_all(x0, y0, z0, sc, gather_tol);
    else
        gather_bins(x0, y0, z0, sc, gather_tol);
    if (gslib_) {
        gslib_->select(x0, y0, z0, sc.candidates, out, exclude_tol);
        return out.size();
    }
    auto& cand = sc.candidates;
    const std::size_t maxd = static_cast<std::size_t>(max_data_);
    if (max_per_octant_ <= 0) {
        if (cand.size() > maxd) {
            std::nth_element(cand.begin(), cand.begin() + static_cast<std::ptrdiff_t>(maxd), cand.end(),
                             neighbor_less);
            cand.resize(maxd);
        }
        std::sort(cand.begin(), cand.end(), neighbor_less);
        out.assign(cand.begin(), cand.end());
        return out.size();
    }
    std::sort(cand.begin(), cand.end(), neighbor_less);
    int count[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const std::size_t cap = std::min<std::size_t>(maxd, 8 * static_cast<std::size_t>(max_per_octant_));
    for (const auto& nb : cand) {
        const int q = octant(x_[nb.index] - x0, y_[nb.index] - y0, z_[nb.index] - z0);
        if (++count[q] > max_per_octant_) continue;
        out.push_back(nb);
        if (out.size() >= cap) break;
    }
    return out.size();
}

}  // namespace gw::estim
