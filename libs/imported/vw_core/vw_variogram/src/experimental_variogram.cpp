// VarioWinReborn/src/core/vw_variogram/src/experimental_variogram.cpp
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
// GW-ADAPT: the Stanford notice covers computeExperimentalVariogramGslib,
// whose pair selection is translated from gamv.f.
#include "vw/variogram/experimental_variogram.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vw::variogram {

namespace {

constexpr double kPi = 3.14159265358979323846;

int findLagBin(double h, double lagSpacing, double lagTolerance, int numLags) {
    for (int k = 0; k < numLags; ++k) {
        const double nominal = k * lagSpacing;
        const double lo = (k == 0) ? 0.0 : (nominal - lagTolerance);
        const double hi = nominal + lagTolerance;
        if (h >= lo && h <= hi) {
            return k;
        }
    }
    return -1;
}

// GW-ADAPT: cancellation / progress helper shared by all paths.
void pollJob(const ComputeParams& params, std::size_t done, std::size_t total) {
    if (params.isCancelled && params.isCancelled()) {
        throw ComputationCancelled("computeExperimentalVariogram: cancelled");
    }
    if (params.progress && total > 0) {
        const std::size_t step = std::max<std::size_t>(1, total / 100);
        if (done % step == 0) {
            params.progress(static_cast<double>(done) / static_cast<double>(total));
        }
    }
}

// 3D counterpart of computeExperimentalVariogram's 2D loop below -- same
// tolerance-cone/binning/tail-head/madogram logic, extended with a z
// coordinate: the unit search vector is built from (directionDeg, dipDeg)
// instead of directionDeg alone, and lag distance is
// sqrt(dx^2+dy^2+dz^2) instead of sqrt(dx^2+dy^2). Deliberately a SEPARATE
// function rather than a modification of the existing 2D loop, so the 2D
// path stays byte-for-byte unchanged (this plan's Global Constraints).
// Every point in dataset.points() MUST have z set -- only called when
// dataset.is3D() is true (checked by the dispatcher below), and every
// direction MUST have dipDeg set (checked by the same dispatcher).
vw::ExperimentalVariogram computeExperimentalVariogram3D(const Dataset& dataset,
                                                           int variableIndex,
                                                           const ComputeParams& params) {
    const double lagTolerance =
        (params.lagTolerance > 0.0) ? params.lagTolerance : (0.5 * params.lagSpacing);
    const auto& points = dataset.points();
    const std::size_t n = points.size();
    const auto vi = static_cast<std::size_t>(variableIndex);

    vw::ExperimentalVariogram result;

    // GW-ADAPT: direction index for progress reporting.
    std::size_t dirIndex = 0;
    for (const auto& dir : params.directions) {
        // GW-ADAPT: horizontal / vertical unit components for the bandwidths.
        const double azRadBand = dir.directionDeg * kPi / 180.0;
        const double dipRadBand = dir.dipDeg.value() * kPi / 180.0;
        const double uhx = std::cos(azRadBand);
        const double uhy = std::sin(azRadBand);
        const double cosDipBand = std::cos(dipRadBand);
        const double sinDipBand = std::sin(dipRadBand);
        // Unit search vector: dip=0 reduces exactly to the 2D (ux,uy)
        // vector below (uz=0, cos(dip)=1), the required 2D-reduction
        // property. dip=90 (straight up/down) collapses ux=uy=0
        // regardless of azimuth, since cos(90)=0.
        const vw::UnitVector3 u = vw::unitVectorFromAzimuthDip(dir.directionDeg, dir.dipDeg.value());
        const double ux = u.x;
        const double uy = u.y;
        const double uz = u.z;
        const double cosTolerance = std::cos(dir.angleToleranceDeg * kPi / 180.0);

        std::vector<double> sumH(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumWSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumW(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<std::size_t> count(static_cast<std::size_t>(params.numLags), 0);

        std::vector<double> sumTail(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumTailSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumHead(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumHeadSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumAbsDiff(static_cast<std::size_t>(params.numLags), 0.0);

        for (std::size_t i = 0; i < n; ++i) {
            pollJob(params, dirIndex * n + i, params.directions.size() * n);  // GW-ADAPT
            for (std::size_t j = i + 1; j < n; ++j) {
                const double dx = points[j].x - points[i].x;
                const double dy = points[j].y - points[i].y;
                const double dz = points[j].z.value() - points[i].z.value();
                const double h = std::sqrt(dx * dx + dy * dy + dz * dz);

                if (h > 0.0) {
                    const double cosTheta = (dx * ux + dy * uy + dz * uz) / h;
                    if (std::abs(cosTheta) < cosTolerance) {
                        continue;
                    }
                    // GW-ADAPT: gamv bandwidths (unlimited by default).
                    if (std::abs(uhx * dy - uhy * dx) > dir.bandwidthH) {
                        continue;
                    }
                    double dxy = std::sqrt(dx * dx + dy * dy);
                    if (dx * uhx + dy * uhy < 0.0) {
                        dxy = -dxy;
                    }
                    if (std::abs(cosDipBand * dz - sinDipBand * dxy) > dir.bandwidthV) {
                        continue;
                    }
                }

                const int bin = findLagBin(h, params.lagSpacing, lagTolerance, params.numLags);
                if (bin < 0) {
                    continue;
                }

                const double wi = points[i].weight;
                const double wj = points[j].weight;
                const double pairWeight = wi * wj;

                double zTail = points[i].values[vi];
                double zHead = points[j].values[vi];
                if (h > 0.0) {
                    const double alongDirection = dx * ux + dy * uy + dz * uz;
                    if (alongDirection < 0.0) {
                        std::swap(zTail, zHead);
                    }
                }

                const double diff = points[i].values[vi] - points[j].values[vi];
                const std::size_t ubin = static_cast<std::size_t>(bin);

                sumH[ubin] += h;
                sumWSq[ubin] += pairWeight * diff * diff;
                sumW[ubin] += pairWeight;
                count[ubin] += 1;

                sumTail[ubin] += pairWeight * zTail;
                sumTailSq[ubin] += pairWeight * zTail * zTail;
                sumHead[ubin] += pairWeight * zHead;
                sumHeadSq[ubin] += pairWeight * zHead * zHead;
                sumAbsDiff[ubin] += pairWeight * std::abs(zHead - zTail);
            }
        }

        vw::DirectionalVariogram directional;
        directional.directionDeg = dir.directionDeg;
        directional.dipDeg = dir.dipDeg;
        ++dirIndex;  // GW-ADAPT
        for (int k = 0; k < params.numLags; ++k) {
            const auto uk = static_cast<std::size_t>(k);
            vw::VariogramLagBin lag;
            lag.pairCount = count[uk];
            lag.meanDistance = (count[uk] > 0) ? (sumH[uk] / count[uk]) : 0.0;
            lag.variogramValue = (sumW[uk] > 0.0) ? (sumWSq[uk] / (2.0 * sumW[uk])) : 0.0;
            lag.pairWeightSum = sumW[uk];  // GW-ADAPT

            if (sumW[uk] > 0.0) {
                lag.meanTail = sumTail[uk] / sumW[uk];
                lag.meanHead = sumHead[uk] / sumW[uk];
                lag.varTail = (sumTailSq[uk] / sumW[uk]) - (lag.meanTail * lag.meanTail);
                lag.varHead = (sumHeadSq[uk] / sumW[uk]) - (lag.meanHead * lag.meanHead);
                lag.madogramValue = sumAbsDiff[uk] / (2.0 * sumW[uk]);

                const double avgVar = (lag.varTail + lag.varHead) / 2.0;
                const double meanDiff = lag.meanTail - lag.meanHead;
                lag.covarianceValue = avgVar + (meanDiff * meanDiff) / 2.0 - lag.variogramValue;

                const double denom = std::sqrt(lag.varTail * lag.varHead);
                if (denom > 0.0) {
                    lag.correlogramValue = lag.covarianceValue / denom;
                    lag.stdVariogramValue = lag.variogramValue / denom;
                }
            }

            directional.lags.push_back(lag);
        }
        result.addDirection(directional);
    }

    return result;
}

} // namespace

vw::ExperimentalVariogram computeExperimentalVariogram(const Dataset& dataset,
                                                         int variableIndex,
                                                         const ComputeParams& params) {
    // Hoisted out of the loop below: is3D() is a pure query over an unchanging
    // dataset, so it need only be evaluated once rather than once per direction.
    const bool datasetIs3D = dataset.is3D();
    for (const auto& dir : params.directions) {
        if (datasetIs3D != dir.dipDeg.has_value()) {
            throw std::invalid_argument(
                "computeExperimentalVariogram: a 3D dataset requires every direction to have "
                "dipDeg set, and a 2D dataset requires none of them to -- mixing 2D and 3D "
                "directions against one dataset is ambiguous (which vertical slice?) and not "
                "allowed");
        }
    }

    if (datasetIs3D) {
        return computeExperimentalVariogram3D(dataset, variableIndex, params);
    }

    // --- Everything below this point is the pre-existing 2D path, BYTE-FOR-
    // BYTE UNCHANGED from before this plan. ---
    const double lagTolerance =
        (params.lagTolerance > 0.0) ? params.lagTolerance : (0.5 * params.lagSpacing);
    const auto& points = dataset.points();
    const std::size_t n = points.size();
    const auto vi = static_cast<std::size_t>(variableIndex);

    vw::ExperimentalVariogram result;

    std::size_t dirIndex = 0;  // GW-ADAPT: progress reporting
    for (const auto& dir : params.directions) {
        const double dirRad = dir.directionDeg * kPi / 180.0;
        const double ux = std::cos(dirRad);
        const double uy = std::sin(dirRad);
        const double cosTolerance = std::cos(dir.angleToleranceDeg * kPi / 180.0);

        std::vector<double> sumH(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumWSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumW(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<std::size_t> count(static_cast<std::size_t>(params.numLags), 0);

        // New accumulators for tail("-h")/head("+h") stats and madogram:
        std::vector<double> sumTail(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumTailSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumHead(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumHeadSq(static_cast<std::size_t>(params.numLags), 0.0);
        std::vector<double> sumAbsDiff(static_cast<std::size_t>(params.numLags), 0.0);

        for (std::size_t i = 0; i < n; ++i) {
            pollJob(params, dirIndex * n + i, params.directions.size() * n);  // GW-ADAPT
            for (std::size_t j = i + 1; j < n; ++j) {
                const double dx = points[j].x - points[i].x;
                const double dy = points[j].y - points[i].y;
                const double h = std::sqrt(dx * dx + dy * dy);

                if (h > 0.0) {
                    const double cosTheta = (dx * ux + dy * uy) / h;
                    if (std::abs(cosTheta) < cosTolerance) {
                        continue;
                    }
                    // GW-ADAPT: gamv horizontal bandwidth (unlimited by default).
                    if (std::abs(ux * dy - uy * dx) > dir.bandwidthH) {
                        continue;
                    }
                }

                const int bin = findLagBin(h, params.lagSpacing, lagTolerance, params.numLags);
                if (bin < 0) {
                    continue;
                }

                const double wi = points[i].weight;
                const double wj = points[j].weight;
                const double pairWeight = wi * wj;

                // Canonicalize tail/head by direction: head is the point
                // reached by moving along +direction from tail. For h==0 the
                // direction is undefined; keep i as tail arbitrarily (doesn't
                // affect the symmetric derived formulas -- see plan header).
                double zTail = points[i].values[vi];
                double zHead = points[j].values[vi];
                if (h > 0.0) {
                    const double alongDirection = dx * ux + dy * uy;
                    if (alongDirection < 0.0) {
                        std::swap(zTail, zHead);
                    }
                }

                const double diff = points[i].values[vi] - points[j].values[vi];
                const std::size_t ubin = static_cast<std::size_t>(bin);

                sumH[ubin] += h;
                sumWSq[ubin] += pairWeight * diff * diff;
                sumW[ubin] += pairWeight;
                count[ubin] += 1;

                sumTail[ubin] += pairWeight * zTail;
                sumTailSq[ubin] += pairWeight * zTail * zTail;
                sumHead[ubin] += pairWeight * zHead;
                sumHeadSq[ubin] += pairWeight * zHead * zHead;
                sumAbsDiff[ubin] += pairWeight * std::abs(zHead - zTail);
            }
        }

        vw::DirectionalVariogram directional;
        directional.directionDeg = dir.directionDeg;
        ++dirIndex;  // GW-ADAPT
        for (int k = 0; k < params.numLags; ++k) {
            const auto uk = static_cast<std::size_t>(k);
            vw::VariogramLagBin lag;
            lag.pairCount = count[uk];
            lag.meanDistance = (count[uk] > 0) ? (sumH[uk] / count[uk]) : 0.0;
            lag.variogramValue = (sumW[uk] > 0.0) ? (sumWSq[uk] / (2.0 * sumW[uk])) : 0.0;
            lag.pairWeightSum = sumW[uk];  // GW-ADAPT

            if (sumW[uk] > 0.0) {
                lag.meanTail = sumTail[uk] / sumW[uk];
                lag.meanHead = sumHead[uk] / sumW[uk];
                lag.varTail = (sumTailSq[uk] / sumW[uk]) - (lag.meanTail * lag.meanTail);
                lag.varHead = (sumHeadSq[uk] / sumW[uk]) - (lag.meanHead * lag.meanHead);
                lag.madogramValue = sumAbsDiff[uk] / (2.0 * sumW[uk]);

                const double avgVar = (lag.varTail + lag.varHead) / 2.0;
                const double meanDiff = lag.meanTail - lag.meanHead;
                lag.covarianceValue = avgVar + (meanDiff * meanDiff) / 2.0 - lag.variogramValue;

                const double denom = std::sqrt(lag.varTail * lag.varHead);
                if (denom > 0.0) {
                    lag.correlogramValue = lag.covarianceValue / denom;
                    lag.stdVariogramValue = lag.variogramValue / denom;
                }
            }

            directional.lags.push_back(lag);
        }
        result.addDirection(directional);
    }

    return result;
}

// GW-ADAPT: GSLIB gamv semantics (see the header). Translated from gamv.f's
// pair loop (lag search, azimuth/dip tolerance, bandwidths, head/tail
// assignment, omnidirectional double counting); accumulation and the derived
// measures use this file's conventions (pair weights, tail/head statistics).
vw::ExperimentalVariogram computeExperimentalVariogramGslib(const Dataset& dataset,
                                                             int variableIndex,
                                                             const ComputeParams& params) {
    constexpr double kEps = 1.0e-20;  // gamv EPSLON
    const auto& points = dataset.points();
    const std::size_t n = points.size();
    const bool is3D = dataset.is3D();
    const auto vi = static_cast<std::size_t>(variableIndex);
    const int numLags = std::max(params.numLags, 0);
    const auto nl = static_cast<std::size_t>(numLags);
    const double xlag = params.lagSpacing;
    const double xltol = (params.lagTolerance > 0.0) ? params.lagTolerance : 0.5 * xlag;
    // gamv: dismxs = ((nlag + 0.5 - EPSLON) * xlag)^2 with nlag+1 lags
    // after the zero lag, i.e. the last bin index is numLags-1.
    const double maxH = (static_cast<double>(numLags) - 0.5) * xlag;
    const double maxHs = maxH * maxH;

    struct DirGeom {
        double uvxazm, uvyazm, csatol, uvzdec, uvhdec, csdtol, bandh, bandv;
        bool omni, testAzimuth, testDip;
    };
    // The direction cosines are computed in single precision with gamv's
    // PI = 3.14159265, exactly as gamv.f does: e.g. cos(90 deg) is then
    // -4.37e-8 instead of 0, which decides pairs lying exactly on a
    // bandwidth limit (common with regularly spaced drill-hole samples).
    const auto rad = [](double deg) {
        return static_cast<float>(deg) * 3.14159265F / 180.0F;
    };
    std::vector<DirGeom> geom;
    for (const auto& d : params.directions) {
        DirGeom g{};
        const float azmuth = rad(d.directionDeg);  // math angle = 90 - gamv azm
        g.uvxazm = std::cos(azmuth);
        g.uvyazm = std::sin(azmuth);
        const double atol = (d.angleToleranceDeg <= 0.0) ? 45.0 : d.angleToleranceDeg;
        g.csatol = std::cos(rad(atol));
        g.testAzimuth = atol < 90.0;
        g.omni = d.angleToleranceDeg >= 90.0;
        const double dip = d.dipDeg.value_or(0.0);
        const float declin = rad(90.0 - dip);
        g.uvzdec = std::cos(declin);
        g.uvhdec = std::sin(declin);
        const double dtol = (d.dipToleranceDeg <= 0.0) ? 45.0 : d.dipToleranceDeg;
        g.csdtol = std::cos(rad(dtol));
        g.testDip = dtol < 90.0;
        g.bandh = d.bandwidthH;
        g.bandv = d.bandwidthV;
        geom.push_back(g);
    }
    const std::size_t nd = geom.size();

    // Per direction x lag accumulators. "Contribution" sums (sw, sTail, ...)
    // count an omnidirectional pair twice (both orders, as gamv); pair
    // statistics (count, sumH, pairW) count it once.
    struct Acc {
        std::size_t count = 0;
        double sumH = 0.0, pairW = 0.0;
        double sw = 0.0, sSq = 0.0, sTail = 0.0, sTailSq = 0.0, sHead = 0.0, sHeadSq = 0.0, sAbs = 0.0;
    };
    std::vector<Acc> acc(nd * nl);

    for (std::size_t i = 0; i < n; ++i) {
        pollJob(params, i, n);
        const auto& pi = points[i];
        const double zi = is3D ? pi.z.value() : 0.0;
        for (std::size_t j = i + 1; j < n; ++j) {
            const auto& pj = points[j];
            const double dx = pj.x - pi.x;
            const double dy = pj.y - pi.y;
            const double dz = (is3D ? pj.z.value() : 0.0) - zi;
            const double hs = dx * dx + dy * dy + dz * dz;
            if (hs > maxHs) continue;
            const double h = std::sqrt(std::max(hs, 0.0));
            if (h <= kEps) continue;  // gamv lag 1 (zero separation): not reported
            int lagbeg = -1, lagend = -1;
            for (int k = 0; k < numLags; ++k) {
                const double nominal = xlag * static_cast<double>(k);
                if (h >= nominal - xltol && h <= nominal + xltol) {
                    if (lagbeg < 0) lagbeg = k;
                    lagend = k;
                }
            }
            if (lagend < 0) continue;

            const double vI = pi.values[vi];
            const double vJ = pj.values[vi];
            const double pw = pi.weight * pj.weight;
            const double dxyAbs = std::sqrt(std::max(dx * dx + dy * dy, 0.0));

            for (std::size_t id = 0; id < nd; ++id) {
                const DirGeom& g = geom[id];
                double dxy = dxyAbs;
                const double dcazm = (dxy < kEps) ? 1.0 : (dx * g.uvxazm + dy * g.uvyazm) / dxy;
                if (g.testAzimuth && std::abs(dcazm) < g.csatol) continue;
                if (std::abs(g.uvxazm * dy - g.uvyazm * dx) > g.bandh) continue;
                if (dcazm < 0.0) dxy = -dxy;
                const double dcdec = (dxy * g.uvhdec + dz * g.uvzdec) / h;
                if (g.testDip && std::abs(dcdec) < g.csdtol) continue;
                if (std::abs(g.uvhdec * dz - g.uvzdec * dxy) > g.bandv) continue;

                // gamv: head = value at the start of the pair along +direction.
                double vrh, vrt;
                if (dcazm >= 0.0 && dcdec >= 0.0) {
                    vrh = vI;
                    vrt = vJ;
                } else {
                    vrh = vJ;
                    vrt = vI;
                }
                const double diff = vrh - vrt;
                for (int k = lagbeg; k <= lagend; ++k) {
                    Acc& a = acc[id * nl + static_cast<std::size_t>(k)];
                    a.count += 1;
                    a.sumH += h;
                    a.pairW += pw;
                    a.sw += pw;
                    a.sSq += pw * diff * diff;
                    a.sTail += pw * vrt;
                    a.sTailSq += pw * vrt * vrt;
                    a.sHead += pw * vrh;
                    a.sHeadSq += pw * vrh * vrh;
                    a.sAbs += pw * std::abs(diff);
                    if (g.omni) {  // reversed pair (vrtpr = vrh, vrhpr = vrt)
                        a.sw += pw;
                        a.sSq += pw * diff * diff;
                        a.sTail += pw * vrh;
                        a.sTailSq += pw * vrh * vrh;
                        a.sHead += pw * vrt;
                        a.sHeadSq += pw * vrt * vrt;
                        a.sAbs += pw * std::abs(diff);
                    }
                }
            }
        }
    }

    vw::ExperimentalVariogram result;
    for (std::size_t id = 0; id < nd; ++id) {
        vw::DirectionalVariogram directional;
        directional.directionDeg = params.directions[id].directionDeg;
        directional.dipDeg = params.directions[id].dipDeg;
        for (std::size_t k = 0; k < nl; ++k) {
            const Acc& a = acc[id * nl + k];
            vw::VariogramLagBin lag;
            lag.pairCount = a.count;
            lag.meanDistance = (a.count > 0) ? a.sumH / static_cast<double>(a.count) : 0.0;
            lag.pairWeightSum = a.pairW;
            if (a.sw > 0.0) {
                lag.variogramValue = a.sSq / (2.0 * a.sw);
                lag.meanTail = a.sTail / a.sw;
                lag.meanHead = a.sHead / a.sw;
                lag.varTail = (a.sTailSq / a.sw) - lag.meanTail * lag.meanTail;
                lag.varHead = (a.sHeadSq / a.sw) - lag.meanHead * lag.meanHead;
                lag.madogramValue = a.sAbs / (2.0 * a.sw);
                const double avgVar = (lag.varTail + lag.varHead) / 2.0;
                const double meanDiff = lag.meanTail - lag.meanHead;
                lag.covarianceValue = avgVar + (meanDiff * meanDiff) / 2.0 - lag.variogramValue;
                const double denom = std::sqrt(std::max(lag.varTail, 0.0) * std::max(lag.varHead, 0.0));
                if (denom > 0.0) {
                    lag.correlogramValue = lag.covarianceValue / denom;
                    lag.stdVariogramValue = lag.variogramValue / denom;
                }
            }
            directional.lags.push_back(lag);
        }
        result.addDirection(directional);
    }
    if (params.progress) params.progress(1.0);
    return result;
}

} // namespace vw::variogram
