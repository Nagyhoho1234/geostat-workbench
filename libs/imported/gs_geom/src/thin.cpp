// =============================================================================
//  gs_geom/thin.cpp — Polyline & Polygon Thinning / Simplification (Task T-059)
// =============================================================================

#include "thin.hpp"

#include <algorithm>
#include <cmath>
#include <stack>
#include <utility>
#include <vector>
#include <cstddef>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Result;

namespace {

[[nodiscard]] bool vertices_finite(const std::vector<Vertex>& verts, bool has_z) noexcept {
    for (const auto& v : verts) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return false;
        if (has_z && !std::isfinite(v.z)) return false;
    }
    return true;
}

[[nodiscard]] double perp_dist_2d(const Vertex& p, const Vertex& a, const Vertex& b) noexcept {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    if (len2 <= 1e-30) {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    // Distance to the finite segment [a, b] so foldback/hairpin spikes collinear with ab are preserved.
    const double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0);
    const double proj_x = a.x + t * dx;
    const double proj_y = a.y + t * dy;
    return std::hypot(p.x - proj_x, p.y - proj_y);
}

[[nodiscard]] std::vector<Vertex> dp_open(const std::vector<Vertex>& pts, double tol) {
    const std::size_t n = pts.size();
    if (n <= 2) return pts;

    std::vector<uint8_t> keep(n, 0);
    keep.front() = 1;
    keep.back() = 1;

    std::stack<std::pair<std::size_t, std::size_t>> st;
    st.push({0, n - 1});

    while (!st.empty()) {
        const auto [lo, hi] = st.top();
        st.pop();
        if (hi <= lo + 1) continue;

        double max_d = -1.0;
        std::size_t split = lo;
        for (std::size_t i = lo + 1; i < hi; ++i) {
            const double d = perp_dist_2d(pts[i], pts[lo], pts[hi]);
            if (d > max_d) {
                max_d = d;
                split = i;
            }
        }
        if (max_d > tol) {
            keep[split] = 1;
            st.push({lo, split});
            st.push({split, hi});
        }
    }

    std::vector<Vertex> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (keep[i]) out.push_back(pts[i]);
    }
    return out;
}

[[nodiscard]] Result<void> validate_options(const ThinOptions& opts) {
    switch (opts.method) {
        case ThinMethod::KeepEveryNth:
            if (opts.keep_every_nth < 1) {
                return gs::core::make_error(ErrorCode::InvalidArgument, "keep_every_nth must be >= 1");
            }
            return {};
        case ThinMethod::AveragePoints:
            if (opts.average_count < 1) {
                return gs::core::make_error(ErrorCode::InvalidArgument, "average_count must be >= 1");
            }
            return {};
        case ThinMethod::DouglasPeucker:
            if (!std::isfinite(opts.tolerance) || opts.tolerance < 0.0) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                            "Douglas-Peucker tolerance must be finite and >= 0");
            }
            return {};
    }
    return gs::core::make_error(ErrorCode::InvalidArgument, "unknown ThinMethod");
}

}  // namespace

Result<PolylineFeature> thin_polyline(const PolylineFeature& polyline, const ThinOptions& options) {
    if (polyline.vertices.size() < 2) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline must have >= 2 vertices");
    }
    if (!vertices_finite(polyline.vertices, polyline.has_z)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polyline contains non-finite coordinates");
    }
    if (auto ok = validate_options(options); !ok) return ok.error();

    PolylineFeature out = polyline;
    out.is_spline = false;
    const auto& src = polyline.vertices;
    const std::size_t n = src.size();

    if (options.method == ThinMethod::KeepEveryNth) {
        std::vector<Vertex> dst;
        dst.reserve((n + options.keep_every_nth - 1) / options.keep_every_nth + 1);
        for (std::size_t i = 0; i < n; i += options.keep_every_nth) {
            dst.push_back(src[i]);
        }
        if ((n - 1) % options.keep_every_nth != 0) {
            dst.push_back(src.back());
        }
        out.vertices = std::move(dst);
    } else if (options.method == ThinMethod::AveragePoints) {
        if (options.average_count == 1 || n <= 2) {
            out.vertices = src;
        } else {
            std::vector<Vertex> dst;
            dst.push_back(src.front());
            std::size_t i = 1;
            while (i < n - 1) {
                const std::size_t end = std::min(i + options.average_count, n - 1);
                const std::size_t cnt = end - i;
                double sx = 0.0, sy = 0.0, sz = 0.0;
                for (std::size_t k = i; k < end; ++k) {
                    sx += src[k].x;
                    sy += src[k].y;
                    sz += src[k].z;
                }
                const double inv = 1.0 / static_cast<double>(cnt);
                dst.push_back(Vertex{sx * inv, sy * inv, polyline.has_z ? (sz * inv) : 0.0});
                i = end;
            }
            dst.push_back(src.back());
            out.vertices = std::move(dst);
        }
    } else {
        out.vertices = dp_open(src, options.tolerance);
    }
    return out;
}

Result<PolygonFeature> thin_polygon(const PolygonFeature& polygon, const ThinOptions& options) {
    if (polygon.vertices.size() < 3) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon must have >= 3 vertices");
    }
    if (!vertices_finite(polygon.vertices, polygon.has_z)) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "polygon contains non-finite coordinates");
    }
    if (auto ok = validate_options(options); !ok) return ok.error();

    PolygonFeature out = polygon;
    const auto& src = polygon.vertices;
    const std::size_t n = src.size();

    if (options.method == ThinMethod::KeepEveryNth) {
        std::vector<Vertex> dst;
        for (std::size_t i = 0; i < n; i += options.keep_every_nth) {
            dst.push_back(src[i]);
        }
        if (dst.size() < 3) {
            out.vertices = src;  // cannot degenerate polygon below 3 vertices
        } else {
            out.vertices = std::move(dst);
        }
    } else if (options.method == ThinMethod::AveragePoints) {
        if (options.average_count == 1 || n <= 3) {
            out.vertices = src;
        } else {
            std::vector<Vertex> dst;
            std::size_t i = 0;
            while (i < n) {
                const std::size_t end = std::min(i + options.average_count, n);
                const std::size_t cnt = end - i;
                double sx = 0.0, sy = 0.0, sz = 0.0;
                for (std::size_t k = i; k < end; ++k) {
                    sx += src[k].x;
                    sy += src[k].y;
                    sz += src[k].z;
                }
                const double inv = 1.0 / static_cast<double>(cnt);
                dst.push_back(Vertex{sx * inv, sy * inv, polygon.has_z ? (sz * inv) : 0.0});
                i = end;
            }
            out.vertices = (dst.size() >= 3) ? std::move(dst) : src;
        }
    } else {
        // Split closed ring at vertex 0 and its farthest vertex so DP stays symmetric & closed
        std::size_t far_idx = 1;
        double max_d2 = -1.0;
        for (std::size_t i = 1; i < n; ++i) {
            const double dx = src[i].x - src[0].x;
            const double dy = src[i].y - src[0].y;
            const double d2 = dx * dx + dy * dy;
            if (d2 > max_d2) {
                max_d2 = d2;
                far_idx = i;
            }
        }
        std::vector<Vertex> half1(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(far_idx + 1));
        std::vector<Vertex> half2(src.begin() + static_cast<std::ptrdiff_t>(far_idx), src.end());
        half2.push_back(src[0]);

        auto s1 = dp_open(half1, options.tolerance);
        auto s2 = dp_open(half2, options.tolerance);

        std::vector<Vertex> merged;
        merged.reserve(s1.size() + s2.size());
        merged.insert(merged.end(), s1.begin(), s1.end());
        if (s2.size() > 2) {
            merged.insert(merged.end(), s2.begin() + 1, s2.end() - 1);
        }
        out.vertices = (merged.size() >= 3) ? std::move(merged) : src;
    }
    return out;
}

}  // namespace gs::geom
