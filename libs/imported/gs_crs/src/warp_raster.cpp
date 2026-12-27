// =============================================================================
//  gs_crs/warp_raster.cpp — Parallel 10-method Raster Warper, GDAL Warp Adapter
//  & Vector "Convert Coordinates" Math Operations (Task T-022, Ch. 26).
// =============================================================================

#include "warp_raster.hpp"

#include <gs/core/scheduler.hpp>

#include <gdal.h>
#include <gdal_alg.h>
#include <gdal_priv.h>
#include <gdalwarper.h>
#include <ogr_spatialref.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <numbers>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <utility>

namespace gs::crs {

using core::BBox2D;
using core::ErrorCode;
using core::JobContext;
using core::JobScheduler;
using core::Point2D;
using core::Result;

namespace {

void ensure_gdal_registered() {
    static std::once_flag once;
    std::call_once(once, [] { GDALAllRegister(); });
}

[[nodiscard]] inline double cubic_weight(double x) noexcept {
    x = std::abs(x);
    if (x < 1.0) return (1.5 * x - 2.5) * x * x + 1.0;
    if (x < 2.0) return ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0;
    return 0.0;
}

[[nodiscard]] inline uint8_t clamp_u8(double v) noexcept {
    if (!(v > 0.0)) return 0;
    if (v >= 255.0) return 255;
    return static_cast<uint8_t>(std::lround(v));
}

int CPL_STDCALL gdal_job_progress(double dfComplete, const char* /*pszMessage*/, void* pProgressArg) {
    auto* job = static_cast<JobContext*>(pProgressArg);
    if (!job) return TRUE;
    if (job->is_cancelled()) return FALSE;
    job->report_progress(dfComplete, "warp_raster_gdal");
    return TRUE;
}

[[nodiscard]] std::string resolve_target_wkt(const std::string& input_crs) {
    if (input_crs.empty()) return {};
    OGRSpatialReference srs;
    if (srs.SetFromUserInput(input_crs.c_str()) == OGRERR_NONE) {
        char* wkt = nullptr;
        if (srs.exportToWkt(&wkt) == OGRERR_NONE && wkt != nullptr) {
            std::string out(wkt);
            CPLFree(wkt);
            return out;
        }
    }
    return {};
}

// Generic double-precision fallback for non-GDAL-native warps when source raster
// is non-8-bit or has > 4 bands.
Result<void> warp_raster_exact_to_gdal(GDALDatasetH src_ds,
                                       const std::filesystem::path& dst_path,
                                       const GeorefDoc& georef,
                                       const RasterWarpOptions& opts) {
    const int sw_i = GDALGetRasterXSize(src_ds);
    const int sh_i = GDALGetRasterYSize(src_ds);
    const int n_bands = GDALGetRasterCount(src_ds);
    if (sw_i <= 0 || sh_i <= 0 || n_bands <= 0) {
        return core::make_error(ErrorCode::InvalidArgument, "invalid source raster geometry");
    }
    const GDALDataType dtype = GDALGetRasterDataType(GDALGetRasterBand(src_ds, 1));
    GDALDriverH tif_drv = GDALGetDriverByName("GTiff");
    if (!tif_drv) {
        return core::make_error(ErrorCode::UnsupportedFormat, "GDAL GTiff driver unavailable");
    }

    struct DsGuard {
        GDALDatasetH h{nullptr};
        ~DsGuard() { if (h) GDALClose(h); }
    };

    const std::string target_wkt = resolve_target_wkt(georef.target_crs_wkt2);

    // Fast path for standard 8-bit 1..4 band rasters: delegate directly to warp_raster().
    if (dtype == GDT_Byte && n_bands >= 1 && n_bands <= 4) {
        RasterImage src_img;
        src_img.width = static_cast<uint32_t>(sw_i);
        src_img.height = static_cast<uint32_t>(sh_i);
        src_img.bands = static_cast<uint32_t>(n_bands);
        src_img.pixels.resize(static_cast<std::size_t>(sw_i) * static_cast<std::size_t>(sh_i) *
                              static_cast<std::size_t>(n_bands));
        std::vector<int> band_map(static_cast<std::size_t>(n_bands));
        for (int b = 0; b < n_bands; ++b) band_map[static_cast<std::size_t>(b)] = b + 1;
        const CPLErr rerr = GDALDatasetRasterIO(
            src_ds, GF_Read, 0, 0, sw_i, sh_i, src_img.pixels.data(), sw_i, sh_i, GDT_Byte,
            n_bands, band_map.data(), n_bands, sw_i * n_bands, 1);
        if (rerr != CE_None) {
            return core::make_error(ErrorCode::ParseError, "GDAL failed reading source raster");
        }

        auto warped = warp_raster(src_img, georef, opts);
        if (!warped) return warped.error();

        GDALDatasetH dst_ds = GDALCreate(tif_drv, dst_path.string().c_str(),
                                         static_cast<int>(warped->width),
                                         static_cast<int>(warped->height),
                                         n_bands, GDT_Byte, nullptr);
        if (!dst_ds) {
            return core::make_error(ErrorCode::FileNotFound,
                                    "GDAL failed to create output GeoTIFF", dst_path.string());
        }
        DsGuard dst_guard{dst_ds};

        double dst_gt[6]{
            warped->bounds.xmin,
            (warped->bounds.xmax - warped->bounds.xmin) / static_cast<double>(warped->width),
            0.0,
            warped->bounds.ymax,
            0.0,
            -(warped->bounds.ymax - warped->bounds.ymin) / static_cast<double>(warped->height),
        };
        GDALSetGeoTransform(dst_ds, dst_gt);
        if (!target_wkt.empty()) GDALSetProjection(dst_ds, target_wkt.c_str());

        const CPLErr werr = GDALDatasetRasterIO(
            dst_ds, GF_Write, 0, 0,
            static_cast<int>(warped->width), static_cast<int>(warped->height),
            warped->pixels.data(),
            static_cast<int>(warped->width), static_cast<int>(warped->height),
            GDT_Byte, n_bands, band_map.data(), n_bands,
            static_cast<int>(warped->width) * n_bands, 1);
        if (werr != CE_None) {
            return core::make_error(ErrorCode::ParseError, "GDAL failed writing warped GeoTIFF");
        }
        return core::ok_result();
    }

    // General multi-band / float / int path using exact SpatialWarp forward & inverse.
    auto fwd = SpatialWarp::fit_forward(georef);
    if (!fwd) return fwd.error();
    auto inv = SpatialWarp::fit_inverse(georef);
    if (!inv) return inv.error();

    const uint32_t dw = opts.dst_width > 0 ? opts.dst_width : static_cast<uint32_t>(sw_i);
    const uint32_t dh = opts.dst_height > 0 ? opts.dst_height : static_cast<uint32_t>(sh_i);

    BBox2D dst_b{};
    if (opts.dst_bounds.has_value()) {
        dst_b = *opts.dst_bounds;
        if (!std::isfinite(dst_b.xmin) || !std::isfinite(dst_b.xmax) ||
            !std::isfinite(dst_b.ymin) || !std::isfinite(dst_b.ymax) ||
            dst_b.xmax <= dst_b.xmin || dst_b.ymax <= dst_b.ymin) {
            return core::make_error(ErrorCode::InvalidArgument, "invalid destination bounds");
        }
    } else {
        double xmin = std::numeric_limits<double>::infinity();
        double xmax = -std::numeric_limits<double>::infinity();
        double ymin = std::numeric_limits<double>::infinity();
        double ymax = -std::numeric_limits<double>::infinity();
        const double max_c = static_cast<double>(sw_i - 1);
        const double max_r = static_cast<double>(sh_i - 1);
        constexpr int kSamples = 16;
        auto sample = [&](double sx, double sy) {
            const Point2D p = fwd->apply(sx, sy);
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
            xmin = std::min(xmin, p.x);
            xmax = std::max(xmax, p.x);
            ymin = std::min(ymin, p.y);
            ymax = std::max(ymax, p.y);
        };
        for (int i = 0; i <= kSamples; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kSamples);
            sample(t * max_c, 0.0);
            sample(t * max_c, max_r);
            sample(0.0, t * max_r);
            sample(max_c, t * max_r);
        }
        if (!std::isfinite(xmin) || xmax <= xmin || ymax <= ymin) {
            return core::make_error(ErrorCode::InvalidArgument, "warped bounds are degenerate");
        }
        dst_b = BBox2D{xmin, xmax, ymin, ymax};
    }

    const std::size_t src_plane = static_cast<std::size_t>(sw_i) * static_cast<std::size_t>(sh_i);
    const std::size_t dst_plane = static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh);
    std::vector<double> src_buf(src_plane * static_cast<std::size_t>(n_bands), 0.0);
    std::vector<double> dst_buf(dst_plane * static_cast<std::size_t>(n_bands),
                                static_cast<double>(opts.nodata_fill));
    for (int b = 0; b < n_bands; ++b) {
        if (GDALRasterIO(GDALGetRasterBand(src_ds, b + 1), GF_Read, 0, 0, sw_i, sh_i,
                         src_buf.data() + static_cast<std::size_t>(b) * src_plane,
                         sw_i, sh_i, GDT_Float64, 0, 0) != CE_None) {
            return core::make_error(ErrorCode::ParseError, "GDAL failed reading source raster band");
        }
    }

    const double dx = (dw > 1) ? (dst_b.xmax - dst_b.xmin) / static_cast<double>(dw - 1) : 0.0;
    const double dy = (dh > 1) ? (dst_b.ymax - dst_b.ymin) / static_cast<double>(dh - 1) : 0.0;
    const RasterResample mode = opts.resample;
    JobContext local_ctx(opts.max_threads);
    JobContext& ctx = opts.job ? *opts.job : local_ctx;
    JobScheduler sched(opts.max_threads);
    const uint64_t grain = std::max<uint64_t>(1, dh / (sched.max_threads() * 4ULL + 1ULL));

    sched.parallel_for(dh, grain, ctx, [&](uint64_t r0, uint64_t r1, JobContext& jc) {
        for (uint64_t r = r0; r < r1; ++r) {
            if ((r & 31ULL) == 0 && jc.is_cancelled()) return;
            const double wy = dst_b.ymax - static_cast<double>(r) * dy;
            for (uint32_t c = 0; c < dw; ++c) {
                const double wx = dst_b.xmin + static_cast<double>(c) * dx;
                const Point2D sp = inv->apply(wx, wy);
                if (!std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
                if (sp.x < -0.5 || sp.x > static_cast<double>(sw_i) - 0.5 ||
                    sp.y < -0.5 || sp.y > static_cast<double>(sh_i) - 0.5) {
                    continue;
                }
                const std::size_t out_idx = static_cast<std::size_t>(r) * dw + c;
                if (mode == RasterResample::Nearest) {
                    const int ic = std::clamp(static_cast<int>(std::lround(sp.x)), 0, sw_i - 1);
                    const int ir = std::clamp(static_cast<int>(std::lround(sp.y)), 0, sh_i - 1);
                    const std::size_t si = static_cast<std::size_t>(ir) * static_cast<std::size_t>(sw_i) + static_cast<std::size_t>(ic);
                    for (int b = 0; b < n_bands; ++b) {
                        dst_buf[static_cast<std::size_t>(b) * dst_plane + out_idx] =
                            src_buf[static_cast<std::size_t>(b) * src_plane + si];
                    }
                } else if (mode == RasterResample::Bilinear) {
                    const double fx = std::clamp(sp.x, 0.0, static_cast<double>(sw_i - 1));
                    const double fy = std::clamp(sp.y, 0.0, static_cast<double>(sh_i - 1));
                    const int c0 = static_cast<int>(std::floor(fx));
                    const int r0i = static_cast<int>(std::floor(fy));
                    const int c1 = std::min(c0 + 1, sw_i - 1);
                    const int r1i = std::min(r0i + 1, sh_i - 1);
                    const double tx = fx - static_cast<double>(c0);
                    const double ty = fy - static_cast<double>(r0i);
                    const double w00 = (1.0 - tx) * (1.0 - ty);
                    const double w10 = tx * (1.0 - ty);
                    const double w01 = (1.0 - tx) * ty;
                    const double w11 = tx * ty;
                    const std::size_t swz = static_cast<std::size_t>(sw_i);
                    for (int b = 0; b < n_bands; ++b) {
                        const double* plane = src_buf.data() + static_cast<std::size_t>(b) * src_plane;
                        dst_buf[static_cast<std::size_t>(b) * dst_plane + out_idx] =
                            w00 * plane[static_cast<std::size_t>(r0i) * swz + static_cast<std::size_t>(c0)] +
                            w10 * plane[static_cast<std::size_t>(r0i) * swz + static_cast<std::size_t>(c1)] +
                            w01 * plane[static_cast<std::size_t>(r1i) * swz + static_cast<std::size_t>(c0)] +
                            w11 * plane[static_cast<std::size_t>(r1i) * swz + static_cast<std::size_t>(c1)];
                    }
                } else {
                    const double fx = std::clamp(sp.x, 0.0, static_cast<double>(sw_i - 1));
                    const double fy = std::clamp(sp.y, 0.0, static_cast<double>(sh_i - 1));
                    const int ci = static_cast<int>(std::floor(fx));
                    const int ri = static_cast<int>(std::floor(fy));
                    double wx_k[4], wy_k[4];
                    for (int k = -1; k <= 2; ++k) {
                        wx_k[k + 1] = cubic_weight(fx - static_cast<double>(ci + k));
                        wy_k[k + 1] = cubic_weight(fy - static_cast<double>(ri + k));
                    }
                    const std::size_t swz = static_cast<std::size_t>(sw_i);
                    for (int b = 0; b < n_bands; ++b) {
                        const double* plane = src_buf.data() + static_cast<std::size_t>(b) * src_plane;
                        double acc = 0.0, wsum = 0.0;
                        for (int dyi = -1; dyi <= 2; ++dyi) {
                            const int rr = std::clamp(ri + dyi, 0, sh_i - 1);
                            for (int dxi = -1; dxi <= 2; ++dxi) {
                                const int cc = std::clamp(ci + dxi, 0, sw_i - 1);
                                const double w = wy_k[dyi + 1] * wx_k[dxi + 1];
                                wsum += w;
                                acc += w * plane[static_cast<std::size_t>(rr) * swz + static_cast<std::size_t>(cc)];
                            }
                        }
                        dst_buf[static_cast<std::size_t>(b) * dst_plane + out_idx] =
                            (wsum > 1e-12) ? (acc / wsum) : acc;
                    }
                }
            }
        }
    });

    if (ctx.is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "GDAL raster warp cancelled");
    }

    GDALDatasetH dst_ds = GDALCreate(tif_drv, dst_path.string().c_str(),
                                     static_cast<int>(dw), static_cast<int>(dh),
                                     n_bands, dtype, nullptr);
    if (!dst_ds) {
        return core::make_error(ErrorCode::FileNotFound,
                                "GDAL failed to create output GeoTIFF", dst_path.string());
    }
    DsGuard dst_guard{dst_ds};
    double dst_gt[6]{
        dst_b.xmin, (dst_b.xmax - dst_b.xmin) / static_cast<double>(dw), 0.0,
        dst_b.ymax, 0.0, -(dst_b.ymax - dst_b.ymin) / static_cast<double>(dh),
    };
    GDALSetGeoTransform(dst_ds, dst_gt);
    if (!target_wkt.empty()) GDALSetProjection(dst_ds, target_wkt.c_str());

    for (int b = 0; b < n_bands; ++b) {
        if (GDALRasterIO(GDALGetRasterBand(dst_ds, b + 1), GF_Write, 0, 0,
                         static_cast<int>(dw), static_cast<int>(dh),
                         dst_buf.data() + static_cast<std::size_t>(b) * dst_plane,
                         static_cast<int>(dw), static_cast<int>(dh),
                         GDT_Float64, 0, 0) != CE_None) {
            return core::make_error(ErrorCode::ParseError, "GDAL failed writing warped GeoTIFF band");
        }
    }
    return core::ok_result();
}

}  // namespace

// =============================================================================
//  Parallel 10-method backward-mapped Raster Warper
// =============================================================================

Result<RasterImage> warp_raster(const RasterImage& src,
                                const GeorefDoc& georef,
                                const RasterWarpOptions& opts) {
    if (!src.valid()) {
        return core::make_error(ErrorCode::InvalidArgument, "invalid source RasterImage");
    }

    auto fwd = SpatialWarp::fit_forward(georef);
    if (!fwd) return fwd.error();
    auto inv = SpatialWarp::fit_inverse(georef);
    if (!inv) return inv.error();

    const uint32_t dw = opts.dst_width > 0 ? opts.dst_width : src.width;
    const uint32_t dh = opts.dst_height > 0 ? opts.dst_height : src.height;
    if (dw == 0 || dh == 0) {
        return core::make_error(ErrorCode::InvalidArgument, "destination raster dimensions must be > 0");
    }

    // Derive target bounds from perimeter of source raster if not explicitly given.
    BBox2D dst_b{};
    if (opts.dst_bounds.has_value()) {
        dst_b = *opts.dst_bounds;
        if (!std::isfinite(dst_b.xmin) || !std::isfinite(dst_b.xmax) ||
            !std::isfinite(dst_b.ymin) || !std::isfinite(dst_b.ymax) ||
            dst_b.xmax <= dst_b.xmin || dst_b.ymax <= dst_b.ymin) {
            return core::make_error(ErrorCode::InvalidArgument, "invalid destination bounds");
        }
    } else {
        double xmin = std::numeric_limits<double>::infinity();
        double xmax = -std::numeric_limits<double>::infinity();
        double ymin = std::numeric_limits<double>::infinity();
        double ymax = -std::numeric_limits<double>::infinity();
        const double max_c = static_cast<double>(src.width - 1);
        const double max_r = static_cast<double>(src.height - 1);
        constexpr int kSamples = 16;
        auto sample = [&](double sx, double sy) {
            const Point2D p = fwd->apply(sx, sy);
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
            xmin = std::min(xmin, p.x);
            xmax = std::max(xmax, p.x);
            ymin = std::min(ymin, p.y);
            ymax = std::max(ymax, p.y);
        };
        for (int i = 0; i <= kSamples; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kSamples);
            sample(t * max_c, 0.0);
            sample(t * max_c, max_r);
            sample(0.0, t * max_r);
            sample(max_c, t * max_r);
        }
        if (!std::isfinite(xmin) || xmax <= xmin || ymax <= ymin) {
            return core::make_error(ErrorCode::InvalidArgument, "warped bounds are degenerate");
        }
        dst_b = BBox2D{xmin, xmax, ymin, ymax};
    }

    RasterImage out;
    out.width = dw;
    out.height = dh;
    out.bands = src.bands;
    out.bounds = dst_b;
    out.crs_wkt = georef.target_crs_wkt2;
    out.pixels.assign(static_cast<std::size_t>(dw) * dh * src.bands, opts.nodata_fill);

    const double dx = (dw > 1) ? (dst_b.xmax - dst_b.xmin) / static_cast<double>(dw - 1) : 0.0;
    const double dy = (dh > 1) ? (dst_b.ymax - dst_b.ymin) / static_cast<double>(dh - 1) : 0.0;
    const int sw = static_cast<int>(src.width);
    const int sh = static_cast<int>(src.height);
    const uint32_t nb = src.bands;
    const uint8_t* src_ptr = src.pixels.data();
    uint8_t* dst_ptr = out.pixels.data();
    const RasterResample mode = opts.resample;

    JobContext local_ctx(opts.max_threads);
    JobContext& ctx = opts.job ? *opts.job : local_ctx;
    JobScheduler sched(opts.max_threads);
    const uint64_t grain = std::max<uint64_t>(1, dh / (sched.max_threads() * 4ULL + 1ULL));

    sched.parallel_for(dh, grain, ctx, [&](uint64_t r0, uint64_t r1, JobContext& jc) {
        std::vector<double> acc;
        if (mode == RasterResample::Cubic) {
            acc.resize(static_cast<std::size_t>(nb), 0.0);
        }
        for (uint64_t r = r0; r < r1; ++r) {
            if ((r & 31ULL) == 0 && jc.is_cancelled()) return;
            // Row 0 = top (ymax), row dh-1 = bottom (ymin)
            const double wy = dst_b.ymax - static_cast<double>(r) * dy;
            uint8_t* row_out = dst_ptr + static_cast<std::size_t>(r) * dw * nb;

            for (uint32_t c = 0; c < dw; ++c) {
                const double wx = dst_b.xmin + static_cast<double>(c) * dx;
                const Point2D sp = inv->apply(wx, wy);
                if (!std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
                if (sp.x < -0.5 || sp.x > static_cast<double>(sw) - 0.5 ||
                    sp.y < -0.5 || sp.y > static_cast<double>(sh) - 0.5) {
                    continue;
                }

                uint8_t* px = row_out + static_cast<std::size_t>(c) * static_cast<std::size_t>(nb);
                const std::size_t swz = static_cast<std::size_t>(sw);
                const std::size_t nbz = static_cast<std::size_t>(nb);
                if (mode == RasterResample::Nearest) {
                    const int ic = std::clamp(static_cast<int>(std::lround(sp.x)), 0, sw - 1);
                    const int ir = std::clamp(static_cast<int>(std::lround(sp.y)), 0, sh - 1);
                    const uint8_t* s = src_ptr + (static_cast<std::size_t>(ir) * swz + static_cast<std::size_t>(ic)) * nbz;
                    for (uint32_t b = 0; b < nb; ++b) px[b] = s[b];
                } else if (mode == RasterResample::Bilinear) {
                    const double fx = std::clamp(sp.x, 0.0, static_cast<double>(sw - 1));
                    const double fy = std::clamp(sp.y, 0.0, static_cast<double>(sh - 1));
                    const int c0 = static_cast<int>(std::floor(fx));
                    const int r0i = static_cast<int>(std::floor(fy));
                    const int c1 = std::min(c0 + 1, sw - 1);
                    const int r1i = std::min(r0i + 1, sh - 1);
                    const double tx = fx - static_cast<double>(c0);
                    const double ty = fy - static_cast<double>(r0i);
                    const uint8_t* p00 = src_ptr + (static_cast<std::size_t>(r0i) * swz + static_cast<std::size_t>(c0)) * nbz;
                    const uint8_t* p10 = src_ptr + (static_cast<std::size_t>(r0i) * swz + static_cast<std::size_t>(c1)) * nbz;
                    const uint8_t* p01 = src_ptr + (static_cast<std::size_t>(r1i) * swz + static_cast<std::size_t>(c0)) * nbz;
                    const uint8_t* p11 = src_ptr + (static_cast<std::size_t>(r1i) * swz + static_cast<std::size_t>(c1)) * nbz;
                    const double w00 = (1.0 - tx) * (1.0 - ty);
                    const double w10 = tx * (1.0 - ty);
                    const double w01 = (1.0 - tx) * ty;
                    const double w11 = tx * ty;
                    for (uint32_t b = 0; b < nb; ++b) {
                        px[b] = clamp_u8(w00 * p00[b] + w10 * p10[b] + w01 * p01[b] + w11 * p11[b]);
                    }
                } else {
                    // Bicubic Catmull-Rom (4x4 neighborhood)
                    const double fx = std::clamp(sp.x, 0.0, static_cast<double>(sw - 1));
                    const double fy = std::clamp(sp.y, 0.0, static_cast<double>(sh - 1));
                    const int ci = static_cast<int>(std::floor(fx));
                    const int ri = static_cast<int>(std::floor(fy));
                    double wx_k[4], wy_k[4];
                    for (int k = -1; k <= 2; ++k) {
                        wx_k[k + 1] = cubic_weight(fx - static_cast<double>(ci + k));
                        wy_k[k + 1] = cubic_weight(fy - static_cast<double>(ri + k));
                    }
                    std::fill(acc.begin(), acc.end(), 0.0);
                    double wsum = 0.0;
                    for (int dyi = -1; dyi <= 2; ++dyi) {
                        const int rr = std::clamp(ri + dyi, 0, sh - 1);
                        const double wyv = wy_k[dyi + 1];
                        for (int dxi = -1; dxi <= 2; ++dxi) {
                            const int cc = std::clamp(ci + dxi, 0, sw - 1);
                            const double w = wyv * wx_k[dxi + 1];
                            wsum += w;
                            const uint8_t* s =
                                src_ptr + (static_cast<std::size_t>(rr) * swz +
                                           static_cast<std::size_t>(cc)) *
                                              nbz;
                            for (uint32_t b = 0; b < nb; ++b) acc[b] += w * s[b];
                        }
                    }
                    const double inv_w = (wsum > 1e-12) ? (1.0 / wsum) : 1.0;
                    for (uint32_t b = 0; b < nb; ++b) px[b] = clamp_u8(acc[b] * inv_w);
                }
            }
        }
    });

    if (ctx.is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "raster warp cancelled");
    }
    return out;
}

// =============================================================================
//  GDAL Raster Warp Adapter
// =============================================================================

Result<void> warp_raster_gdal(const std::filesystem::path& src_path,
                              const std::filesystem::path& dst_path,
                              const GeorefDoc& georef,
                              const RasterWarpOptions& opts) {
    ensure_gdal_registered();

    if (opts.job && opts.job->is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "GDAL raster warp cancelled");
    }

    const auto poly_m = parse_poly_warp_method(georef.warp_method);
    const auto rbf_m = parse_rbf_warp_method(georef.warp_method);
    if (!poly_m.has_value() && !rbf_m.has_value()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "unknown raster warp method", georef.warp_method);
    }

    GDALDatasetH src_ds = GDALOpen(src_path.string().c_str(), GA_ReadOnly);
    if (!src_ds) {
        return core::make_error(ErrorCode::FileNotFound,
                                "GDAL failed to open source raster", src_path.string());
    }
    struct DsGuard {
        GDALDatasetH h{nullptr};
        ~DsGuard() { if (h) GDALClose(h); }
    };
    DsGuard src_guard{src_ds};

    // Route non-GDAL-native warp methods (FirstOrderBilinear, NaturalCubicSpline,
    // MarkovSpline, ExponentialSpline, RationalQuadraticSpline, InverseDistanceSquared)
    // through our exact SpatialWarp + warp_raster kernel instead of silently downgrading.
    const bool gdal_native =
        (poly_m.has_value() && *poly_m != PolyWarpMethod::FirstOrderBilinear) ||
        (rbf_m.has_value() && *rbf_m == RbfWarpMethod::ThinPlateSpline);
    if (!gdal_native) {
        return warp_raster_exact_to_gdal(src_ds, dst_path, georef, opts);
    }

    std::vector<GDAL_GCP> gcps;
    for (const GeorefPoint& p : georef.points) {
        if (!p.enabled) continue;
        GDAL_GCP g{};
        g.pszId = const_cast<char*>(p.id.c_str());
        g.pszInfo = const_cast<char*>("");
        g.dfGCPPixel = p.src_x;
        g.dfGCPLine = p.src_y;
        g.dfGCPX = p.dst_x;
        g.dfGCPY = p.dst_y;
        g.dfGCPZ = 0.0;
        gcps.push_back(g);
    }
    if (gcps.size() < 3) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "GDAL raster warp requires at least 3 enabled GCPs");
    }

    // Determine GDAL transformer type: TPS vs Polynomial order 1/2/3.
    const bool use_tps = rbf_m.has_value();
    int poly_order = 1;
    if (poly_m.has_value()) {
        if (*poly_m == PolyWarpMethod::SecondOrderPolynomial) poly_order = 2;
        else if (*poly_m == PolyWarpMethod::ThirdOrderPolynomial) poly_order = 3;
    }

    void* xform_arg = use_tps
                          ? GDALCreateTPSTransformer(static_cast<int>(gcps.size()), gcps.data(), FALSE)
                          : GDALCreateGCPTransformer(static_cast<int>(gcps.size()), gcps.data(), poly_order, FALSE);
    if (!xform_arg) {
        return core::make_error(ErrorCode::SingularMatrix,
                                "GDAL failed to build GCP/TPS transformer");
    }
    GDALTransformerFunc xform_fn = use_tps ? GDALTPSTransform : GDALGCPTransform;

    double dst_gt[6]{};
    int dst_x = 0, dst_y = 0;
    const CPLErr sug_err = GDALSuggestedWarpOutput(src_ds, xform_fn, xform_arg, dst_gt, &dst_x, &dst_y);
    if (sug_err != CE_None || dst_x <= 0 || dst_y <= 0) {
        if (use_tps) GDALDestroyTPSTransformer(xform_arg);
        else GDALDestroyGCPTransformer(xform_arg);
        return core::make_error(ErrorCode::InvalidArgument,
                                "GDALSuggestedWarpOutput failed");
    }

    if (opts.dst_bounds.has_value()) {
        const BBox2D& b = *opts.dst_bounds;
        if (!std::isfinite(b.xmin) || !std::isfinite(b.xmax) ||
            !std::isfinite(b.ymin) || !std::isfinite(b.ymax) ||
            b.xmax <= b.xmin || b.ymax <= b.ymin) {
            if (use_tps) GDALDestroyTPSTransformer(xform_arg);
            else GDALDestroyGCPTransformer(xform_arg);
            return core::make_error(ErrorCode::InvalidArgument, "invalid destination bounds");
        }
        if (opts.dst_width > 0) dst_x = static_cast<int>(opts.dst_width);
        if (opts.dst_height > 0) dst_y = static_cast<int>(opts.dst_height);
        dst_gt[0] = b.xmin;
        dst_gt[1] = (b.xmax - b.xmin) / static_cast<double>(dst_x);
        dst_gt[2] = 0.0;
        dst_gt[3] = b.ymax;
        dst_gt[4] = 0.0;
        dst_gt[5] = -(b.ymax - b.ymin) / static_cast<double>(dst_y);
    } else {
        if (opts.dst_width > 0) {
            dst_gt[1] = dst_gt[1] * static_cast<double>(dst_x) / static_cast<double>(opts.dst_width);
            dst_x = static_cast<int>(opts.dst_width);
        }
        if (opts.dst_height > 0) {
            dst_gt[5] = dst_gt[5] * static_cast<double>(dst_y) / static_cast<double>(opts.dst_height);
            dst_y = static_cast<int>(opts.dst_height);
        }
    }

    GDALDriverH tif_drv = GDALGetDriverByName("GTiff");
    if (!tif_drv) {
        if (use_tps) GDALDestroyTPSTransformer(xform_arg);
        else GDALDestroyGCPTransformer(xform_arg);
        return core::make_error(ErrorCode::UnsupportedFormat, "GDAL GTiff driver unavailable");
    }

    const int n_bands = GDALGetRasterCount(src_ds);
    const GDALDataType dtype = GDALGetRasterDataType(GDALGetRasterBand(src_ds, 1));
    GDALDatasetH dst_ds = GDALCreate(tif_drv, dst_path.string().c_str(),
                                     dst_x, dst_y, n_bands, dtype, nullptr);
    if (!dst_ds) {
        if (use_tps) GDALDestroyTPSTransformer(xform_arg);
        else GDALDestroyGCPTransformer(xform_arg);
        return core::make_error(ErrorCode::FileNotFound,
                                "GDAL failed to create output GeoTIFF", dst_path.string());
    }
    DsGuard dst_guard{dst_ds};
    GDALSetGeoTransform(dst_ds, dst_gt);

    const std::string target_wkt = resolve_target_wkt(georef.target_crs_wkt2);
    if (!target_wkt.empty()) {
        GDALSetProjection(dst_ds, target_wkt.c_str());
    }

    // Build dst-pixel -> src-pixel transformer via GenImgProjTransformer over GCPs.
    // Attach GCPs to an in-memory copy using canonical WKT (GDALSetGCPs expects WKT).
    GDALDriverH mem_drv = GDALGetDriverByName("MEM");
    GDALDatasetH mem_src = GDALCreateCopy(mem_drv, "", src_ds, FALSE, nullptr, nullptr, nullptr);
    DsGuard mem_guard{mem_src};
    GDALSetGCPs(mem_src, static_cast<int>(gcps.size()), gcps.data(), target_wkt.c_str());

    if (use_tps) GDALDestroyTPSTransformer(xform_arg);
    else GDALDestroyGCPTransformer(xform_arg);

    char** xform_opts = nullptr;
    if (use_tps) {
        xform_opts = CSLSetNameValue(xform_opts, "METHOD", "GCP_TPS");
    } else {
        xform_opts = CSLSetNameValue(xform_opts, "METHOD", "GCP_POLYNOMIAL");
        xform_opts = CSLSetNameValue(xform_opts, "MAX_GCP_ORDER", std::to_string(poly_order).c_str());
    }

    void* gen_xform = GDALCreateGenImgProjTransformer2(mem_src, dst_ds, xform_opts);
    CSLDestroy(xform_opts);
    if (!gen_xform) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "GDALCreateGenImgProjTransformer2 failed");
    }

    GDALWarpOptions* wopts = GDALCreateWarpOptions();
    wopts->hSrcDS = mem_src;
    wopts->hDstDS = dst_ds;
    wopts->nBandCount = n_bands;
    wopts->panSrcBands = static_cast<int*>(CPLMalloc(sizeof(int) * static_cast<std::size_t>(n_bands)));
    wopts->panDstBands = static_cast<int*>(CPLMalloc(sizeof(int) * static_cast<std::size_t>(n_bands)));
    for (int i = 0; i < n_bands; ++i) {
        wopts->panSrcBands[i] = i + 1;
        wopts->panDstBands[i] = i + 1;
    }
    wopts->eResampleAlg = (opts.resample == RasterResample::Nearest)
                              ? GRA_NearestNeighbour
                              : (opts.resample == RasterResample::Cubic ? GRA_Cubic : GRA_Bilinear);
    wopts->pfnTransformer = GDALGenImgProjTransform;
    wopts->pTransformerArg = gen_xform;
    if (opts.job) {
        wopts->pfnProgress = gdal_job_progress;
        wopts->pProgressArg = opts.job;
    }

    GDALWarpOperation op;
    CPLErr err = op.Initialize(wopts);
    if (err == CE_None) {
        err = op.ChunkAndWarpImage(0, 0, dst_x, dst_y);
    }

    GDALDestroyGenImgProjTransformer(gen_xform);
    GDALDestroyWarpOptions(wopts);

    if (opts.job && opts.job->is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "GDAL raster warp cancelled");
    }
    if (err != CE_None) {
        return core::make_error(ErrorCode::ParseError, "GDALWarpOperation failed");
    }
    return core::ok_result();
}

// =============================================================================
//  Vector "Convert Coordinates" Math Operations (Ch. 26)
// =============================================================================

Result<std::vector<Point2D>> convert_vector_coordinates(std::span<const Point2D> points,
                                                        const VectorCoordTransform& xform) {
    if (!std::isfinite(xform.param_x) || !std::isfinite(xform.param_y) ||
        !std::isfinite(xform.angle_deg)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "VectorCoordTransform parameters must be finite");
    }
    if (xform.op == VectorMathOp::Divide && (xform.param_x == 0.0 || xform.param_y == 0.0)) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "VectorCoordTransform Divide rejects zero divisor");
    }

    for (std::size_t i = 0; i < points.size(); ++i) {
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "non-finite vector coordinate", "index " + std::to_string(i));
        }
    }

    std::vector<Point2D> out(points.size());
    const double rad = xform.angle_deg * (std::numbers::pi / 180.0);
    const double cs = std::cos(rad);
    const double sn = std::sin(rad);

    for (std::size_t i = 0; i < points.size(); ++i) {
        const double x = points[i].x;
        const double y = points[i].y;
        switch (xform.op) {
            case VectorMathOp::Add:
                out[i] = Point2D{x + xform.param_x, y + xform.param_y};
                break;
            case VectorMathOp::Subtract:
                out[i] = Point2D{x - xform.param_x, y - xform.param_y};
                break;
            case VectorMathOp::Multiply:
                out[i] = Point2D{x * xform.param_x, y * xform.param_y};
                break;
            case VectorMathOp::Divide:
                out[i] = Point2D{x / xform.param_x, y / xform.param_y};
                break;
            case VectorMathOp::MirrorX:
                out[i] = Point2D{2.0 * xform.param_x - x, y};
                break;
            case VectorMathOp::MirrorY:
                out[i] = Point2D{x, 2.0 * xform.param_y - y};
                break;
            case VectorMathOp::RotateCCW: {
                const double dx = x - xform.param_x;
                const double dy = y - xform.param_y;
                out[i] = Point2D{xform.param_x + cs * dx - sn * dy,
                                 xform.param_y + sn * dx + cs * dy};
                break;
            }
            case VectorMathOp::SwapXY:
                out[i] = Point2D{y, x};
                break;
        }
    }
    return out;
}

Result<std::vector<Point2D>> convert_vector_coordinates(
    std::span<const Point2D> points,
    std::span<const VectorCoordTransform> pipeline) {
    std::vector<Point2D> cur(points.begin(), points.end());
    for (const VectorCoordTransform& step : pipeline) {
        auto next = convert_vector_coordinates(cur, step);
        if (!next) return next.error();
        cur = std::move(*next);
    }
    return cur;
}

}  // namespace gs::crs
