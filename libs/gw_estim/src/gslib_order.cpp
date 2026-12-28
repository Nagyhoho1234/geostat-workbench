// gw_estim/src/gslib_order.cpp — GSLIB-compatible neighbour ordering for
// oracle parity (new Workbench code; WS7b). The sort (sortem.f), the super
// block bookkeeping (setsupr.f, getindx.f, picksupr.f), the selection of
// srchsupr.f and kb2d's insertion search are translated from GSLIB, including
// their single-precision arithmetic, hence the Stanford notice below.
// ---------------------------------------------------------------------------
// Stanford notice (GSLIB-derived code, Geostatistics Workbench decision D20)
//
// Parts of this file are a C++ translation of GSLIB Fortran routines
// (C.V. Deutsch and A.G. Journel, Stanford Center for Reservoir Forecasting,
// "GSLIB: Geostatistical Software Library and User's Guide").
//
// Copyright (C) 1996, The Board of Trustees of the Leland Stanford Junior
// University.  All rights reserved.
//
// The programs in GSLIB are distributed in the hope that they will be
// useful, but WITHOUT ANY WARRANTY.  No author or distributor accepts
// responsibility to anyone for the consequences of using them or for
// whether they serve any particular purpose or work at all, unless he
// says so in writing.  Everyone is granted permission to copy, modify
// and redistribute the programs in GSLIB, but only under the condition
// that this notice and the above copyright notice remain intact.
// ---------------------------------------------------------------------------
#include "gslib_order.hpp"

#include <algorithm>
#include <cmath>

namespace gw::estim::detail {

namespace {

// sortem.f (Singleton's quicksort, ACM 347) on keys a[ib..ie] (1-based)
// carrying one companion array b. Not stable: the order of equal keys
// depends on the input sequence, which is why it is reproduced here.
template <class T>
void sortem(float* a, T* b, int ib, int ie) {
    int lt[65], ut[65];
    int i = ib, j = ie, m = 1, p, q, k;
    float ta, xa;
    T tb, xb;
L10:
    if (j - i - 1 < 0) goto L100;
    if (j - i - 1 == 0) goto L90;
    p = (j + i) / 2;
    ta = a[p];
    a[p] = a[i];
    tb = b[p];
    b[p] = b[i];
    q = j;
    k = i;
L20:
    k = k + 1;
    if (k > q) goto L60;
    if (a[k] <= ta) goto L20;
L30:
    if (a[q] < ta) goto L40;
    q = q - 1;
    if (q > k) goto L30;
    goto L50;
L40:
    xa = a[k];
    a[k] = a[q];
    a[q] = xa;
    xb = b[k];
    b[k] = b[q];
    b[q] = xb;
    q = q - 1;
    goto L20;
L50:
    q = k - 1;
L60:
    a[i] = a[q];
    a[q] = ta;
    b[i] = b[q];
    b[q] = tb;
    if (2 * q <= i + j) goto L70;
    lt[m] = i;
    ut[m] = q - 1;
    i = q + 1;
    goto L80;
L70:
    lt[m] = q + 1;
    ut[m] = j;
    j = q - 1;
L80:
    m = m + 1;
    goto L10;
L90:
    if (a[i] <= a[j]) goto L100;
    xa = a[i];
    a[i] = a[j];
    a[j] = xa;
    xb = b[i];
    b[i] = b[j];
    b[j] = xb;
L100:
    m = m - 1;
    if (m <= 0) return;
    i = lt[m];
    j = ut[m];
    goto L10;
}

// getindx.f: 1-based cell index, clamped to [1, n].
std::int64_t getindx(std::int64_t n, float mn, float siz, float loc) {
    std::int64_t index = static_cast<std::int64_t>((loc - mn) / siz + 1.5f);
    if (index < 1) index = 1;
    if (index > n) index = n;
    return index;
}

// setrot.f with its single-precision angle arithmetic.
std::array<std::array<double, 3>, 3> setrot_single(float ang1, float ang2, float ang3, float anis1, float anis2) {
    const float deg2rad = 3.141592654f / 180.0f;
    float alpha;
    if (ang1 >= 0.0f && ang1 < 270.0f)
        alpha = (90.0f - ang1) * deg2rad;
    else
        alpha = (450.0f - ang1) * deg2rad;
    const float beta = -1.0f * ang2 * deg2rad;
    const float theta = ang3 * deg2rad;
    const double sina = std::sin(alpha), sinb = std::sin(beta), sint = std::sin(theta);
    const double cosa = std::cos(alpha), cosb = std::cos(beta), cost = std::cos(theta);
    const double sinbcosa = sinb * cosa, sinbsina = sinb * sina;
    const double afac1 = 1.0 / static_cast<double>(std::max(anis1, 1e-20f));
    const double afac2 = 1.0 / static_cast<double>(std::max(anis2, 1e-20f));
    std::array<std::array<double, 3>, 3> r{};
    r[0] = {cosb * cosa, cosb * sina, -sinb};
    r[1] = {afac1 * (-cost * sina + sint * sinbcosa), afac1 * (cost * cosa + sint * sinbsina), afac1 * (sint * cosb)};
    r[2] = {afac2 * (sint * sina + cost * sinbcosa), afac2 * (-sint * cosa + cost * sinbsina), afac2 * (cost * cosb)};
    return r;
}

// sqdist.f: the separation is formed in single precision.
double sqdist(const std::array<std::array<double, 3>, 3>& r, float x1, float y1, float z1, float x2, float y2,
              float z2) {
    const double dx = static_cast<double>(x1 - x2), dy = static_cast<double>(y1 - y2),
                 dz = static_cast<double>(z1 - z2);
    const double c1 = r[0][0] * dx + r[0][1] * dy + r[0][2] * dz;
    const double c2 = r[1][0] * dx + r[1][1] * dy + r[1][2] * dz;
    const double c3 = r[2][0] * dx + r[2][1] * dy + r[2][2] * dz;
    return c1 * c1 + c2 * c2 + c3 * c3;
}

}  // namespace

std::unique_ptr<GslibOrder> GslibOrder::kt3d(std::span<const double> x, std::span<const double> y,
                                             std::span<const double> z, const engines::SearchParams& p,
                                             const GridDef& g) {
    auto o = std::make_unique<GslibOrder>();
    const std::size_t nd = x.size();
    o->xf_.resize(nd);
    o->yf_.resize(nd);
    o->zf_.resize(nd);
    for (std::size_t i = 0; i < nd; ++i) {
        o->xf_[i] = static_cast<float>(x[i]);
        o->yf_[i] = static_cast<float>(y[i]);
        o->zf_[i] = static_cast<float>(z[i]);
    }
    o->max_data_ = p.max_data;
    o->noct_ = std::max(0, p.max_per_octant);
    const float radius = static_cast<float>(std::min(p.radii[0], 1e30));
    const float radius1 = static_cast<float>(std::min(p.radii[1], 1e30));
    const float radius2 = static_cast<float>(std::min(p.radii[2], 1e30));
    o->radsqd_ = radius * radius;
    o->radius_ = std::sqrt(o->radsqd_);
    o->rot_ = setrot_single(static_cast<float>(p.angles[0]), static_cast<float>(p.angles[1]),
                            static_cast<float>(p.angles[2]), radius1 / radius, radius2 / radius);

    // setsupr.f (MAXSBX = MAXSBY = MAXSBZ = 100 in kt3d).
    const auto nx = g.nx, ny = g.ny, nz = g.nz;
    o->nxsup_ = std::min<std::int64_t>(nx, 100);
    o->nysup_ = std::min<std::int64_t>(ny, 100);
    o->nzsup_ = std::min<std::int64_t>(nz, 100);
    const float xsiz = static_cast<float>(g.xsiz), ysiz = static_cast<float>(g.ysiz),
                zsiz = static_cast<float>(g.zsiz);
    o->xsizsup_ = static_cast<float>(nx) * xsiz / static_cast<float>(o->nxsup_);
    o->ysizsup_ = static_cast<float>(ny) * ysiz / static_cast<float>(o->nysup_);
    o->zsizsup_ = static_cast<float>(nz) * zsiz / static_cast<float>(o->nzsup_);
    o->xmnsup_ = (static_cast<float>(g.xmn) - 0.5f * xsiz) + 0.5f * o->xsizsup_;
    o->ymnsup_ = (static_cast<float>(g.ymn) - 0.5f * ysiz) + 0.5f * o->ysizsup_;
    o->zmnsup_ = (static_cast<float>(g.zmn) - 0.5f * zsiz) + 0.5f * o->zsizsup_;
    const std::int64_t nxysp = o->nxsup_ * o->nysup_;
    o->bx_.resize(nd);
    o->by_.resize(nd);
    o->bz_.resize(nd);
    std::vector<float> tmp(nd + 1);
    std::vector<std::size_t> pos(nd + 1);
    for (std::size_t i = 0; i < nd; ++i) {
        o->bx_[i] = getindx(o->nxsup_, o->xmnsup_, o->xsizsup_, o->xf_[i]);
        o->by_[i] = getindx(o->nysup_, o->ymnsup_, o->ysizsup_, o->yf_[i]);
        o->bz_[i] = getindx(o->nzsup_, o->zmnsup_, o->zsizsup_, o->zf_[i]);
        tmp[i + 1] = static_cast<float>(o->bx_[i] + (o->by_[i] - 1) * o->nxsup_ + (o->bz_[i] - 1) * nxysp);
        pos[i + 1] = i;
    }
    if (nd > 0) sortem(tmp.data(), pos.data(), 1, static_cast<int>(nd));
    std::vector<std::size_t> rank(nd);
    for (std::size_t k = 1; k <= nd; ++k) rank[pos[k]] = k - 1;
    // srchsupr visits the super-block offsets in picksup's (i, j, k) order,
    // i.e. blocks in lexicographic (ix, iy, iz) order, and the data of a block
    // in their setsupr-sorted order.
    o->seq_.resize(nd);
    for (std::size_t i = 0; i < nd; ++i) {
        const auto b = static_cast<std::uint64_t>(((o->bx_[i] - 1) * o->nysup_ + (o->by_[i] - 1)) * o->nzsup_ +
                                                  (o->bz_[i] - 1));
        o->seq_[i] = b * static_cast<std::uint64_t>(nd) + rank[i];
    }
    // picksupr.f: offsets whose closest corner-to-corner distance is in range.
    const std::int64_t ox = 2 * o->nxsup_ - 1, oy = 2 * o->nysup_ - 1, oz = 2 * o->nzsup_ - 1;
    o->offset_ok_.assign(static_cast<std::size_t>(ox * oy * oz), 0);
    for (std::int64_t i = -(o->nxsup_ - 1); i <= o->nxsup_ - 1; ++i)
        for (std::int64_t j = -(o->nysup_ - 1); j <= o->nysup_ - 1; ++j)
            for (std::int64_t k = -(o->nzsup_ - 1); k <= o->nzsup_ - 1; ++k) {
                const float xo = static_cast<float>(i) * o->xsizsup_;
                const float yo = static_cast<float>(j) * o->ysizsup_;
                const float zo = static_cast<float>(k) * o->zsizsup_;
                double shortest = 1.0e21;
                for (int i1 : {-1, 1})
                    for (int j1 : {-1, 1})
                        for (int k1 : {-1, 1})
                            for (int i2 : {-1, 1})
                                for (int j2 : {-1, 1})
                                    for (int k2 : {-1, 1}) {
                                        const float xdis = static_cast<float>(i1 - i2) * 0.5f * o->xsizsup_ + xo;
                                        const float ydis = static_cast<float>(j1 - j2) * 0.5f * o->ysizsup_ + yo;
                                        const float zdis = static_cast<float>(k1 - k2) * 0.5f * o->zsizsup_ + zo;
                                        const double h = sqdist(o->rot_, 0.0f, 0.0f, 0.0f, xdis, ydis, zdis);
                                        shortest = std::min(shortest, h);
                                    }
                if (static_cast<float>(shortest) <= o->radsqd_)
                    o->offset_ok_[static_cast<std::size_t>(((i + o->nxsup_ - 1) * oy + (j + o->nysup_ - 1)) * oz +
                                                           (k + o->nzsup_ - 1))] = 1;
            }
    return o;
}

std::unique_ptr<GslibOrder> GslibOrder::kb2d(std::span<const double> x, std::span<const double> y,
                                             const engines::SearchParams& p) {
    auto o = std::make_unique<GslibOrder>();
    o->kb2d_ = true;
    o->xf_.resize(x.size());
    o->yf_.resize(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        o->xf_[i] = static_cast<float>(x[i]);
        o->yf_[i] = static_cast<float>(y[i]);
    }
    o->max_data_ = p.max_data;
    const float radius = static_cast<float>(std::min(p.radii[0], 1e19));
    o->radsqd_ = radius * radius;
    return o;
}

void GslibOrder::select(double x0, double y0, double z0, std::vector<Neighbor>& cand, std::vector<Neighbor>& out,
                        double exclude_tol) const {
    out.clear();
    if (kb2d_) {
        // N-28: find() hands the exclusion to the GSLIB order; kb2d has no
        // cross-validation of its own, so drop the excluded data before its selection.
        if (exclude_tol >= 0.0)
            std::erase_if(cand, [&](const Neighbor& c) {
                // kb2d is 2D: no z coordinates are kept (zf_ is empty).
                const std::size_t i = c.index;
                const double l1 = std::abs(static_cast<double>(xf_[i] - static_cast<float>(x0))) +
                                  std::abs(static_cast<double>(yf_[i] - static_cast<float>(y0)));
                return l1 <= exclude_tol;
            });
        select_kb2d(static_cast<float>(x0), static_cast<float>(y0), cand, out);
    } else
        select_kt3d(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(z0), cand, out, exclude_tol);
}

void GslibOrder::select_kt3d(float xloc, float yloc, float zloc, std::vector<Neighbor>& cand,
                             std::vector<Neighbor>& out, double exclude_tol) const {
    // Candidate sequence of srchsupr: visiting order of the super blocks.
    std::sort(cand.begin(), cand.end(),
              [&](const Neighbor& a, const Neighbor& b) { return seq_[a.index] < seq_[b.index]; });
    const std::int64_t ix = getindx(nxsup_, xmnsup_, xsizsup_, xloc);
    const std::int64_t iy = getindx(nysup_, ymnsup_, ysizsup_, yloc);
    const std::int64_t iz = getindx(nzsup_, zmnsup_, zsizsup_, zloc);
    const std::int64_t oy = 2 * nysup_ - 1, oz = 2 * nzsup_ - 1;
    std::vector<float> key(1);
    std::vector<std::size_t> idx(1);
    for (const Neighbor& c : cand) {
        const std::size_t i = c.index;
        const std::int64_t di = bx_[i] - ix, dj = by_[i] - iy, dk = bz_[i] - iz;
        const auto off = static_cast<std::size_t>(((di + nxsup_ - 1) * oy + (dj + nysup_ - 1)) * oz + (dk + nzsup_ - 1));
        if (!offset_ok_[off]) continue;
        const float ddx = std::abs(xloc - xf_[i]), ddy = std::abs(yloc - yf_[i]), ddz = std::abs(zloc - zf_[i]);
        if (ddx > radius_ || ddy > radius_ || ddz > radius_) continue;
        const double h = sqdist(rot_, xloc, yloc, zloc, xf_[i], yf_[i], zf_[i]);
        if (static_cast<float>(h) > radsqd_) continue;
        key.push_back(static_cast<float>(h));
        idx.push_back(i);
    }
    const int nclose = static_cast<int>(key.size()) - 1;
    if (nclose > 0) sortem(key.data(), idx.data(), 1, nclose);

    std::vector<Neighbor> picked;
    if (noct_ <= 0) {
        for (std::size_t j = 1; j <= static_cast<std::size_t>(nclose); ++j) picked.push_back({idx[j], key[j]});
    } else {
        int inoct[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        const int nt = 8 * noct_;
        for (int j = 1; j <= nclose; ++j) {
            const std::size_t i = idx[static_cast<std::size_t>(j)];
            const float dx = xf_[i] - xloc, dy = yf_[i] - yloc, dz = zf_[i] - zloc;
            int iq;
            if (dz < 0.0f) {
                iq = 8;
                if (dx <= 0.0f && dy > 0.0f) iq = 5;
                if (dx > 0.0f && dy >= 0.0f) iq = 6;
                if (dx < 0.0f && dy <= 0.0f) iq = 7;
            } else {
                iq = 4;
                if (dx <= 0.0f && dy > 0.0f) iq = 1;
                if (dx > 0.0f && dy >= 0.0f) iq = 2;
                if (dx < 0.0f && dy <= 0.0f) iq = 3;
            }
            if (++inoct[iq - 1] <= noct_) {
                picked.push_back({i, key[static_cast<std::size_t>(j)]});
                if (static_cast<int>(picked.size()) == nt) break;
            }
        }
    }
    // kt3d's loading loop: skip the validated location (cross-validation), keep ndmax.
    for (const Neighbor& nb : picked) {
        if (exclude_tol >= 0.0) {
            const std::size_t i = nb.index;
            const double l1 = std::abs(static_cast<double>(xf_[i] - xloc)) +
                              std::abs(static_cast<double>(yf_[i] - yloc)) +
                              std::abs(static_cast<double>(zf_[i] - zloc));
            if (l1 <= exclude_tol) continue;
        }
        if (static_cast<int>(out.size()) >= max_data_) break;
        out.push_back(nb);
    }
}

void GslibOrder::select_kb2d(float xloc, float yloc, std::vector<Neighbor>& cand, std::vector<Neighbor>& out) const {
    // kb2d visits every datum in index order and keeps an insertion-sorted list.
    std::sort(cand.begin(), cand.end(), [](const Neighbor& a, const Neighbor& b) { return a.index < b.index; });
    const auto ndmax = static_cast<std::size_t>(max_data_);
    std::vector<float> dist;
    std::vector<std::size_t> nums;
    dist.reserve(ndmax);
    nums.reserve(ndmax);
    for (const Neighbor& c : cand) {
        const std::size_t id = c.index;
        const float dx = xf_[id] - xloc, dy = yf_[id] - yloc;
        const float h2 = dx * dx + dy * dy;
        if (h2 > radsqd_) continue;
        if (dist.size() == ndmax && h2 > dist.back()) continue;
        if (dist.size() < ndmax) {
            dist.push_back(0.0f);
            nums.push_back(0);
        }
        dist.back() = h2;
        nums.back() = id;
        if (dist.size() == 1) continue;
        const std::size_t n1 = dist.size() - 1;
        for (std::size_t k = 0; k < n1; ++k) {
            if (h2 < dist[k]) {
                for (std::size_t j = n1; j > k; --j) {
                    dist[j] = dist[j - 1];
                    nums[j] = nums[j - 1];
                }
                dist[k] = h2;
                nums[k] = id;
                break;
            }
        }
    }
    for (std::size_t k = 0; k < dist.size(); ++k) out.push_back({nums[k], dist[k]});
}

}  // namespace gw::estim::detail
