// gw_engines/src/vw/back_transform.cpp — GSLIB normal-score back-transform
// (new Workbench code; WS4). Translated from GSLIB backtr.f / powint.f /
// locate.f, hence the Stanford notice below.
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
#include "vw_adapters.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace gw::engines::vw_adapters {
namespace {

constexpr double kEps = 1.0e-20;   // powint EPSLON

// powint.f: power interpolation of y between (xlow, ylow) and (xhigh, yhigh).
double powint(double xlow, double xhigh, double ylow, double yhigh, double xval, double pow) noexcept {
    if ((xhigh - xlow) < kEps) return (yhigh + ylow) / 2.0;
    return ylow + (yhigh - ylow) * std::pow((xval - xlow) / (xhigh - xlow), pow);
}

Error bad_table(std::string message) {
    return make_gw_error(ErrorCode::InvalidArgument, kBadTransformTable, std::move(message));
}

}  // namespace

double standard_normal_cdf(double y) noexcept {
    return 0.5 * std::erfc(-y / std::sqrt(2.0));
}

Result<void> validate_transform_table(const TransformTable& t) {
    const auto& tab = t.table;
    if (tab.empty()) return bad_table("transform table is empty");
    for (std::size_t i = 0; i < tab.size(); ++i) {
        if (!std::isfinite(tab[i].first) || !std::isfinite(tab[i].second))
            return bad_table("transform table has a non-finite entry at row " + std::to_string(i + 1));
        if (i > 0 && (tab[i].first < tab[i - 1].first || tab[i].second < tab[i - 1].second))
            return bad_table("transform table must be monotonic increasing (row " + std::to_string(i + 1) + ")");
    }
    // NaN bounds or tail parameters slip through every ordered comparison (N-66).
    if (std::isnan(t.zmin) || std::isnan(t.zmax)) return bad_table("zmin and zmax must be numbers");
    if (t.zmin > tab.front().first)
        return bad_table("zmin must not be larger than the first table value");
    if (t.zmax < tab.back().first)
        return bad_table("zmax must not be less than the last table value");
    if (t.upper.option == 4 && tab.back().first <= 0.0)
        return bad_table("the hyperbolic upper tail needs a positive last table value");
    if (t.lower.option == 2 && !(t.lower.param > 0.0 && std::isfinite(t.lower.param)))
        return bad_table("the power lower tail needs a positive parameter");
    if ((t.upper.option == 2 || t.upper.option == 4) && !(t.upper.param > 0.0 && std::isfinite(t.upper.param)))
        return bad_table("the power/hyperbolic upper tail needs a positive parameter");
    return {};
}

// backtr.f (function) followed by the backtr driver's clamp to [zmin, zmax].
double back_transform_value(const TransformTable& t, double y) noexcept {
    if (std::isnan(y) || t.table.empty()) return std::numeric_limits<double>::quiet_NaN();
    const auto& tab = t.table;
    const std::size_t nt = tab.size();
    const double z1 = tab.front().first, y1 = tab.front().second;
    const double zn = tab.back().first, yn = tab.back().second;
    double z;
    if (y <= y1) {
        z = z1;
        const double cdflo = standard_normal_cdf(y1);
        const double cdfbt = standard_normal_cdf(y);
        if (t.lower.option == 1) {
            z = powint(0.0, cdflo, t.zmin, z1, cdfbt, 1.0);
        } else if (t.lower.option == 2) {
            z = powint(0.0, cdflo, t.zmin, z1, cdfbt, 1.0 / t.lower.param);
        }
    } else if (y >= yn) {
        z = zn;
        const double cdfhi = standard_normal_cdf(yn);
        const double cdfbt = standard_normal_cdf(y);
        if (t.upper.option == 1) {
            z = powint(cdfhi, 1.0, zn, t.zmax, cdfbt, 1.0);
        } else if (t.upper.option == 2) {
            z = powint(cdfhi, 1.0, zn, t.zmax, cdfbt, 1.0 / t.upper.param);
        } else if (t.upper.option == 4) {
            const double w = t.upper.param;
            const double lambda = std::pow(zn, w) * 0.5 * std::erfc(yn / std::sqrt(2.0));
            // 1 - G(y) via erfc keeps precision far in the tail.
            const double tail = 0.5 * std::erfc(y / std::sqrt(2.0));
            z = tail > 0.0 ? std::pow(lambda / tail, 1.0 / w) : t.zmax;
        }
    } else {
        // locate.f: largest j with y_j <= y (here y1 < y < yn), then interpolate.
        const auto it = std::upper_bound(tab.begin(), tab.end(), y,
                                         [](double v, const auto& e) { return v < e.second; });
        std::size_t j = static_cast<std::size_t>(it - tab.begin());   // first entry with y_j > y
        j = std::clamp<std::size_t>(j, 1, nt - 1);
        z = powint(tab[j - 1].second, tab[j].second, tab[j - 1].first, tab[j].first, y, 1.0);
    }
    if (z < t.zmin) z = t.zmin;
    if (z > t.zmax) z = t.zmax;
    return z;
}

}  // namespace gw::engines::vw_adapters
