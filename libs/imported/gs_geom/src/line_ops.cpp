// =============================================================================
//  gs_geom/line_ops.cpp — Polyline connect / break / intersection operations
//  (Task T-060, Ch. 28 "Connect Polylines", "Break Polyline", "Break Polyline
//  at Intersections", "Intersection Points").
// =============================================================================

#include "line_ops.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstddef>
#include <span>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Point3D;
using gs::core::Result;
using gs::core::Unexpected;

namespace {

using LD = long double;

// Tolerance used for all geometric decisions (endpoint touching, collinearity,
// snapping a break to a vertex, intersection-point deduplication), relative to
// the largest coordinate magnitude of the input. Far below the 1e-9 accuracy
// gate; it never limits the precision of a computed crossing.
constexpr LD kGeomRelTol = 1e-12L;

// Relative threshold below which two segment directions are treated as
// parallel (|cross(r, s)| <= kParallelRelTol * |r| * |s|).
constexpr LD kParallelRelTol = 1e-16L;

[[nodiscard]] bool finite(double v) noexcept { return std::isfinite(v); }

template <typename T>
[[nodiscard]] Result<T> invalid(std::string message, std::string detail = {}) {
    return Result<T>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

// --- Validation helpers ------------------------------------------------------

[[nodiscard]] bool valid_vertices(const std::vector<Vertex>& vertices, bool has_z) noexcept {
    for (const Vertex& v : vertices) {
        if (!finite(v.x) || !finite(v.y) || (has_z && !finite(v.z))) return false;
    }
    return true;
}

[[nodiscard]] bool valid_polyline(const PolylineFeature& pl) noexcept {
    return pl.vertices.size() >= 2 && valid_vertices(pl.vertices, pl.has_z);
}

// --- Object names (Ch. 28) ---------------------------------------------------
// A default name ("Polyline", "3D Polyline", "Spline Polyline") is replaced by
// the target default name; a user-assigned (custom) name is retained.
[[nodiscard]] bool is_default_polyline_name(std::string_view id) noexcept {
    return id == "Polyline" || id == "3D Polyline" || id == "Spline Polyline";
}

[[nodiscard]] std::string result_polyline_name(const std::string& source_id, bool has_z) {
    if (is_default_polyline_name(source_id)) return has_z ? "3D Polyline" : "Polyline";
    return source_id;
}

[[nodiscard]] PolylineFeature make_piece(const PolylineFeature& source,
                                         std::vector<Vertex> vertices) {
    PolylineFeature out;
    out.id = result_polyline_name(source.id, source.has_z);
    out.has_z = source.has_z;
    out.is_spline = false;
    if (!source.has_z) {
        for (Vertex& v : vertices) v.z = 0.0;
    }
    out.vertices = std::move(vertices);
    out.attributes = source.attributes;
    return out;
}

[[nodiscard]] bool all_same_xy(const std::vector<Vertex>& vertices) noexcept {
    for (std::size_t i = 1; i < vertices.size(); ++i) {
        if (vertices[i].x != vertices[0].x || vertices[i].y != vertices[0].y) return false;
    }
    return true;
}

// --- Coordinate scale --------------------------------------------------------
// Largest |x| / |y| magnitude across the given vertices, floored at 1.
[[nodiscard]] LD coordinate_scale(std::span<const Vertex> vertices) noexcept {
    LD scale = 1.0L;
    for (const Vertex& v : vertices) {
        scale = std::max(scale, std::fabs(static_cast<LD>(v.x)));
        scale = std::max(scale, std::fabs(static_cast<LD>(v.y)));
    }
    return scale;
}

// =============================================================================
//  1. Connect Polylines
// =============================================================================

struct Chain {
    std::vector<Vertex> verts;
};

[[nodiscard]] LD endpoint_distance(const Vertex& a, const Vertex& b) noexcept {
    const LD dx = static_cast<LD>(a.x) - static_cast<LD>(b.x);
    const LD dy = static_cast<LD>(a.y) - static_cast<LD>(b.y);
    return std::hypot(dx, dy);
}

// =============================================================================
//  Segment / curve intersection (long double)
// =============================================================================

struct RawHit {
    double x{0.0};
    double y{0.0};
    double z{0.0};
    bool has_z{false};
    std::size_t seg_a{0};
    std::size_t seg_b{0};
    double t_a{0.0};
    double t_b{0.0};
};

// Intersects segment a0->a1 with segment b0->b1 in extended precision and
// appends 0, 1 or 2 hits (2 only for a collinear overlap with positive length).
// `coord_tol` is the absolute geometric tolerance derived from the coordinate
// scale; it is used only for acceptance / touching decisions, never to alter
// the computed crossing position.
void intersect_segments(const Vertex& a0, const Vertex& a1, bool a_z, const Vertex& b0,
                        const Vertex& b1, bool b_z, std::size_t seg_a, std::size_t seg_b,
                        LD coord_tol, std::vector<RawHit>& out) {
    const LD ax = static_cast<LD>(a0.x);
    const LD ay = static_cast<LD>(a0.y);
    const LD bx = static_cast<LD>(a1.x);
    const LD by = static_cast<LD>(a1.y);
    const LD cx = static_cast<LD>(b0.x);
    const LD cy = static_cast<LD>(b0.y);
    const LD dx = static_cast<LD>(b1.x);
    const LD dy = static_cast<LD>(b1.y);

    const LD rx = bx - ax;
    const LD ry = by - ay;
    const LD sx = dx - cx;
    const LD sy = dy - cy;
    const LD rlen = std::hypot(rx, ry);
    const LD slen = std::hypot(sx, sy);
    if (!(rlen > 0.0L) || !(slen > 0.0L)) return;  // degenerate segment

    auto emit = [&out, &a0, &a1, &b0, &b1, a_z, b_z, seg_a, seg_b, ax, ay, rx, ry](LD t, LD u) {
        t = std::clamp(t, 0.0L, 1.0L);
        u = std::clamp(u, 0.0L, 1.0L);
        RawHit h;
        h.x = static_cast<double>(ax + t * rx);
        h.y = static_cast<double>(ay + t * ry);
        const LD za = a_z ? static_cast<LD>(a0.z) + t * (static_cast<LD>(a1.z) - static_cast<LD>(a0.z))
                          : 0.0L;
        const LD zb = b_z ? static_cast<LD>(b0.z) + u * (static_cast<LD>(b1.z) - static_cast<LD>(b0.z))
                          : 0.0L;
        h.has_z = a_z || b_z;
        if (a_z && b_z) {
            h.z = static_cast<double>(0.5L * (za + zb));
        } else if (a_z) {
            h.z = static_cast<double>(za);
        } else if (b_z) {
            h.z = static_cast<double>(zb);
        } else {
            h.z = 0.0;
        }
        h.seg_a = seg_a;
        h.seg_b = seg_b;
        h.t_a = static_cast<double>(t);
        h.t_b = static_cast<double>(u);
        out.push_back(h);
    };

    const LD denom = rx * sy - ry * sx;
    const LD parallel_tol = kParallelRelTol * rlen * slen;

    if (std::fabs(denom) > parallel_tol) {
        // Non-parallel: solve a0 + t*r = b0 + u*s.
        const LD qpx = cx - ax;
        const LD qpy = cy - ay;
        const LD t = (qpx * sy - qpy * sx) / denom;
        const LD u = (qpx * ry - qpy * rx) / denom;
        const LD tol_t = coord_tol / rlen;
        const LD tol_u = coord_tol / slen;
        if (t < -tol_t || t > 1.0L + tol_t || u < -tol_u || u > 1.0L + tol_u) return;
        emit(t, u);
        return;
    }

    // Parallel: only a collinear pair can intersect. Distance from b0 to the
    // infinite line through a0 along r.
    const LD dist = std::fabs((cx - ax) * ry - (cy - ay) * rx) / rlen;
    if (dist > coord_tol) return;

    // Collinear: project both B endpoints onto the A parameter, intersect the
    // two [0, 1] intervals and emit the overlap endpoints.
    const LD r2 = rx * rx + ry * ry;
    LD t0 = ((cx - ax) * rx + (cy - ay) * ry) / r2;
    LD t1 = ((dx - ax) * rx + (dy - ay) * ry) / r2;
    if (t0 > t1) std::swap(t0, t1);
    LD lo = std::max<LD>(0.0L, t0);
    LD hi = std::min<LD>(1.0L, t1);
    const LD tol_t = coord_tol / rlen;
    if (lo > hi) {
        if (lo - hi > tol_t) return;  // disjoint with a gap
        const LD mid = 0.5L * (lo + hi);
        lo = mid;
        hi = mid;
    }
    lo = std::clamp(lo, 0.0L, 1.0L);
    hi = std::clamp(hi, 0.0L, 1.0L);

    const LD s2 = sx * sx + sy * sy;
    const auto u_of = [&ax, &ay, &rx, &ry, &cx, &cy, &sx, &sy, s2](LD t) {
        const LD px = ax + t * rx;
        const LD py = ay + t * ry;
        return ((px - cx) * sx + (py - cy) * sy) / s2;
    };
    emit(lo, u_of(lo));
    if (hi - lo > tol_t) emit(hi, u_of(hi));
}

[[nodiscard]] Result<void> validate_curve(const Curve& curve, std::size_t index) {
    const std::string detail = "object index " + std::to_string(index);
    if (curve.closed) {
        if (curve.vertices.size() < 3) {
            return invalid<void>("closed curve requires at least 3 vertices", detail);
        }
    } else if (curve.vertices.size() < 2) {
        return invalid<void>("curve requires at least 2 vertices", detail);
    }
    if (!valid_vertices(curve.vertices, curve.has_z)) {
        return invalid<void>("curve has a non-finite coordinate", detail);
    }
    return gs::core::ok_result();
}

// All raw intersections between two curves (no deduplication).
// Uses curve-level AABB rejection and a uniform 2D grid spatial filter for
// larger curves while preserving exact deterministic (segment_a, segment_b) order.
[[nodiscard]] std::vector<RawHit> intersect_curve_pair(const Curve& a, const Curve& b,
                                                       LD coord_tol) {
    std::vector<RawHit> hits;
    const std::size_t na = a.segment_count();
    const std::size_t nb = b.segment_count();
    if (na == 0 || nb == 0) return hits;
    const std::size_t va = a.vertices.size();
    const std::size_t vb = b.vertices.size();

    auto curve_bbox = [](const Curve& c, double& xmin, double& xmax, double& ymin, double& ymax) {
        xmin = xmax = c.vertices[0].x;
        ymin = ymax = c.vertices[0].y;
        for (std::size_t i = 1; i < c.vertices.size(); ++i) {
            xmin = std::min(xmin, c.vertices[i].x);
            xmax = std::max(xmax, c.vertices[i].x);
            ymin = std::min(ymin, c.vertices[i].y);
            ymax = std::max(ymax, c.vertices[i].y);
        }
    };

    const double pad = static_cast<double>(coord_tol);
    double axmin = 0.0, axmax = 0.0, aymin = 0.0, aymax = 0.0;
    double bxmin = 0.0, bxmax = 0.0, bymin = 0.0, bymax = 0.0;
    curve_bbox(a, axmin, axmax, aymin, aymax);
    curve_bbox(b, bxmin, bxmax, bymin, bymax);
    if (axmax + pad < bxmin || bxmax + pad < axmin ||
        aymax + pad < bymin || bymax + pad < aymin) {
        return hits;
    }

    if (na * nb <= 256) {
        for (std::size_t i = 0; i < na; ++i) {
            const Vertex& a0 = a.vertices[i];
            const Vertex& a1 = a.vertices[(i + 1) % va];
            const double s_axmin = std::min(a0.x, a1.x) - pad;
            const double s_axmax = std::max(a0.x, a1.x) + pad;
            const double s_aymin = std::min(a0.y, a1.y) - pad;
            const double s_aymax = std::max(a0.y, a1.y) + pad;
            if (s_axmax < bxmin || s_axmin > bxmax || s_aymax < bymin || s_aymin > bymax) continue;
            for (std::size_t j = 0; j < nb; ++j) {
                const Vertex& b0 = b.vertices[j];
                const Vertex& b1 = b.vertices[(j + 1) % vb];
                if (std::max(b0.x, b1.x) < s_axmin || std::min(b0.x, b1.x) > s_axmax ||
                    std::max(b0.y, b1.y) < s_aymin || std::min(b0.y, b1.y) > s_aymax) {
                    continue;
                }
                intersect_segments(a0, a1, a.has_z, b0, b1, b.has_z, i, j, coord_tol, hits);
            }
        }
        return hits;
    }

    // Overlap region padded by tolerance.
    const double ov_xmin = std::max(axmin, bxmin) - pad;
    const double ov_xmax = std::min(axmax, bxmax) + pad;
    const double ov_ymin = std::max(aymin, bymin) - pad;
    const double ov_ymax = std::min(aymax, bymax) + pad;

    struct SegBox {
        double xmin, xmax, ymin, ymax;
        std::size_t idx;
    };

    std::vector<SegBox> b_boxes;
    b_boxes.reserve(nb);
    for (std::size_t j = 0; j < nb; ++j) {
        const Vertex& b0 = b.vertices[j];
        const Vertex& b1 = b.vertices[(j + 1) % vb];
        const double xmin = std::min(b0.x, b1.x);
        const double xmax = std::max(b0.x, b1.x);
        const double ymin = std::min(b0.y, b1.y);
        const double ymax = std::max(b0.y, b1.y);
        if (xmax < ov_xmin || xmin > ov_xmax || ymax < ov_ymin || ymin > ov_ymax) continue;
        b_boxes.push_back(SegBox{xmin, xmax, ymin, ymax, j});
    }
    if (b_boxes.empty()) return hits;

    // Build uniform 2D grid over the overlap region.
    const double span_x = std::max(ov_xmax - ov_xmin, 1e-12);
    const double span_y = std::max(ov_ymax - ov_ymin, 1e-12);
    const std::size_t target_dim = std::clamp<std::size_t>(
        static_cast<std::size_t>(std::sqrt(static_cast<double>(b_boxes.size()))), 1, 256);
    const std::size_t gx = (ov_xmax > ov_xmin) ? target_dim : 1;
    const std::size_t gy = (ov_ymax > ov_ymin) ? target_dim : 1;
    const double inv_dx = static_cast<double>(gx) / span_x;
    const double inv_dy = static_cast<double>(gy) / span_y;

    auto cell_x = [&](double x) noexcept -> std::size_t {
        if (gx <= 1) return 0;
        const double f = (x - ov_xmin) * inv_dx;
        if (f <= 0.0) return 0;
        if (f >= static_cast<double>(gx - 1)) return gx - 1;
        return static_cast<std::size_t>(f);
    };
    auto cell_y = [&](double y) noexcept -> std::size_t {
        if (gy <= 1) return 0;
        const double f = (y - ov_ymin) * inv_dy;
        if (f <= 0.0) return 0;
        if (f >= static_cast<double>(gy - 1)) return gy - 1;
        return static_cast<std::size_t>(f);
    };

    std::vector<std::vector<std::size_t>> grid(gx * gy);
    std::vector<std::size_t> overflow_b;
    constexpr std::size_t kMaxCellsPerSeg = 64;

    for (std::size_t bi = 0; bi < b_boxes.size(); ++bi) {
        const SegBox& sb = b_boxes[bi];
        const std::size_t x0 = cell_x(sb.xmin - pad);
        const std::size_t x1 = cell_x(sb.xmax + pad);
        const std::size_t y0 = cell_y(sb.ymin - pad);
        const std::size_t y1 = cell_y(sb.ymax + pad);
        const std::size_t span_cells = (x1 - x0 + 1) * (y1 - y0 + 1);
        if (span_cells > kMaxCellsPerSeg) {
            overflow_b.push_back(bi);
        } else {
            for (std::size_t cy = y0; cy <= y1; ++cy) {
                for (std::size_t cx = x0; cx <= x1; ++cx) {
                    grid[cy * gx + cx].push_back(bi);
                }
            }
        }
    }

    std::vector<std::uint32_t> seen(b_boxes.size(), 0);
    std::uint32_t stamp = 0;
    std::vector<std::size_t> candidates;
    candidates.reserve(32);

    for (std::size_t i = 0; i < na; ++i) {
        const Vertex& a0 = a.vertices[i];
        const Vertex& a1 = a.vertices[(i + 1) % va];
        const double s_axmin = std::min(a0.x, a1.x) - pad;
        const double s_axmax = std::max(a0.x, a1.x) + pad;
        const double s_aymin = std::min(a0.y, a1.y) - pad;
        const double s_aymax = std::max(a0.y, a1.y) + pad;
        if (s_axmax < ov_xmin || s_axmin > ov_xmax || s_aymax < ov_ymin || s_aymin > ov_ymax) {
            continue;
        }

        if (++stamp == 0) {
            std::fill(seen.begin(), seen.end(), 0);
            stamp = 1;
        }
        candidates.clear();

        auto consider = [&](std::size_t bi) {
            if (seen[bi] == stamp) return;
            seen[bi] = stamp;
            const SegBox& sb = b_boxes[bi];
            if (sb.xmax < s_axmin || sb.xmin > s_axmax || sb.ymax < s_aymin || sb.ymin > s_aymax) {
                return;
            }
            candidates.push_back(sb.idx);
        };

        for (std::size_t bi : overflow_b) consider(bi);

        const std::size_t x0 = cell_x(s_axmin);
        const std::size_t x1 = cell_x(s_axmax);
        const std::size_t y0 = cell_y(s_aymin);
        const std::size_t y1 = cell_y(s_aymax);
        for (std::size_t cy = y0; cy <= y1; ++cy) {
            for (std::size_t cx = x0; cx <= x1; ++cx) {
                for (std::size_t bi : grid[cy * gx + cx]) consider(bi);
            }
        }

        if (candidates.size() > 1) {
            std::sort(candidates.begin(), candidates.end());
        }
        for (std::size_t j : candidates) {
            const Vertex& b0 = b.vertices[j];
            const Vertex& b1 = b.vertices[(j + 1) % vb];
            intersect_segments(a0, a1, a.has_z, b0, b1, b.has_z, i, j, coord_tol, hits);
        }
    }
    return hits;
}

// --- 2D point deduplication (spatial hash) -----------------------------------

class PointDeduper {
public:
    explicit PointDeduper(LD tolerance)
        : tol_(tolerance), cell_(tolerance > 0.0L ? tolerance * 2.0L : 1.0L) {}

    // True when (x, y) is farther than the tolerance from every stored point
    // (the point is then stored).
    [[nodiscard]] bool try_add(double x, double y) {
        if (tol_ <= 0.0L) {
            points_.emplace_back(x, y);
            return true;
        }
        const std::int64_t cx = cell_index(x);
        const std::int64_t cy = cell_index(y);
        const LD tol2 = tol_ * tol_;
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                const CellKey key{cx + dx, cy + dy};
                const auto it = cells_.find(key);
                if (it == cells_.end()) continue;
                for (const std::size_t idx : it->second) {
                    const LD ddx = static_cast<LD>(x) - points_[idx].first;
                    const LD ddy = static_cast<LD>(y) - points_[idx].second;
                    if (ddx * ddx + ddy * ddy <= tol2) return false;
                }
            }
        }
        points_.emplace_back(x, y);
        cells_[CellKey{cx, cy}].push_back(points_.size() - 1);
        return true;
    }

private:
    [[nodiscard]] std::int64_t cell_index(double v) const noexcept {
        const LD scaled = std::floor(static_cast<LD>(v) / cell_);
        constexpr LD kMinSafe = static_cast<LD>(std::numeric_limits<std::int64_t>::min() / 2);
        constexpr LD kMaxSafe = static_cast<LD>(std::numeric_limits<std::int64_t>::max() / 2);
        if (!std::isfinite(static_cast<double>(scaled))) return 0;
        if (scaled <= kMinSafe) return std::numeric_limits<std::int64_t>::min() / 2;
        if (scaled >= kMaxSafe) return std::numeric_limits<std::int64_t>::max() / 2;
        return static_cast<std::int64_t>(scaled);
    }

    struct CellKey {
        std::int64_t x{0};
        std::int64_t y{0};
        [[nodiscard]] bool operator==(const CellKey& other) const noexcept {
            return x == other.x && y == other.y;
        }
    };
    struct CellHash {
        [[nodiscard]] std::size_t operator()(const CellKey& k) const noexcept {
            std::uint64_t a = static_cast<std::uint64_t>(k.x);
            std::uint64_t b = static_cast<std::uint64_t>(k.y);
            a ^= a >> 33;
            a *= 0xff51afd7ed558ccdULL;
            a ^= a >> 33;
            b ^= b >> 29;
            b *= 0xc4ceb9fe1a85ec53ULL;
            b ^= b >> 32;
            return static_cast<std::size_t>(a ^ b);
        }
    };

    LD tol_;
    LD cell_;
    std::vector<std::pair<double, double>> points_;
    std::unordered_map<CellKey, std::vector<std::size_t>, CellHash> cells_;
};

// =============================================================================
//  Polyline splitting at parameter positions
// =============================================================================

struct SplitPos {
    std::size_t seg{0};
    double t{0.0};
};

// Splits `source` at the given (segment, t) positions. Cuts at the very first
// or very last vertex are ignored; duplicate cuts are merged; a cut at an
// interior vertex splits there without duplicating the vertex. Inserted break
// vertices carry linearly interpolated Z on 3D polylines. A source without any
// effective cut yields a single unchanged (but renamed / despline-d) copy.
[[nodiscard]] Result<std::vector<PolylineFeature>> split_polyline(
    const PolylineFeature& source, std::span<const SplitPos> cuts, LD coord_tol) {
    if (!valid_polyline(source)) {
        if (source.vertices.size() < 2) {
            return invalid<std::vector<PolylineFeature>>("polyline requires at least 2 vertices");
        }
        return invalid<std::vector<PolylineFeature>>("polyline has a non-finite coordinate");
    }

    const std::size_t n = source.vertices.size();

    auto single = [&source]() {
        std::vector<PolylineFeature> one;
        one.push_back(make_piece(source, source.vertices));
        return one;
    };

    // Cumulative 2D arclength at every vertex.
    std::vector<LD> cum(n, 0.0L);
    for (std::size_t i = 1; i < n; ++i) {
        const LD dx = static_cast<LD>(source.vertices[i].x) -
                      static_cast<LD>(source.vertices[i - 1].x);
        const LD dy = static_cast<LD>(source.vertices[i].y) -
                      static_cast<LD>(source.vertices[i - 1].y);
        cum[i] = cum[i - 1] + std::hypot(dx, dy);
    }
    const LD total = cum[n - 1];
    if (!(total > 0.0L)) return single();  // all vertices coincide

    // Map every cut to an arclength position; drop cuts at the ends.
    std::vector<std::pair<LD, SplitPos>> ordered;
    ordered.reserve(cuts.size());
    for (const SplitPos& c : cuts) {
        if (c.seg >= n - 1) continue;
        const LD t = std::clamp(static_cast<LD>(c.t), 0.0L, 1.0L);
        const LD s = cum[c.seg] + t * (cum[c.seg + 1] - cum[c.seg]);
        if (s <= coord_tol || s >= total - coord_tol) continue;
        ordered.push_back({s, SplitPos{c.seg, static_cast<double>(t)}});
    }
    if (ordered.empty()) return single();

    std::sort(ordered.begin(), ordered.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.first != rhs.first) return lhs.first < rhs.first;
        if (lhs.second.seg != rhs.second.seg) return lhs.second.seg < rhs.second.seg;
        return lhs.second.t < rhs.second.t;
    });
    std::vector<SplitPos> kept;
    kept.reserve(ordered.size());
    LD last_s = -1.0L;
    bool have_last = false;
    for (const auto& entry : ordered) {
        if (have_last && entry.first - last_s <= coord_tol) continue;
        kept.push_back(entry.second);
        last_s = entry.first;
        have_last = true;
    }

    // Group the cuts by segment; snap cuts within tolerance of a segment end
    // onto that vertex.
    std::vector<std::vector<LD>> breaks(n - 1);
    for (const SplitPos& pos : kept) {
        const std::size_t seg = std::min(pos.seg, n - 2);
        const LD seg_len = cum[seg + 1] - cum[seg];
        const LD t_eps = seg_len > 0.0L ? std::min(0.5L, coord_tol / seg_len) : 0.5L;
        const LD t = std::clamp(static_cast<LD>(pos.t), 0.0L, 1.0L);
        if (t <= t_eps) {
            if (seg == 0) continue;  // start vertex: not a split
            breaks[seg - 1].push_back(1.0L);
        } else if (t >= 1.0L - t_eps) {
            if (seg >= n - 2) continue;  // end vertex: not a split
            breaks[seg + 1].push_back(0.0L);
        } else {
            breaks[seg].push_back(t);
        }
    }

    std::vector<PolylineFeature> pieces;
    std::vector<Vertex> cur;
    cur.push_back(source.vertices[0]);

    auto finish_piece = [&pieces, &cur, &source](const Vertex& next_start) {
        if (cur.size() >= 2 && !all_same_xy(cur)) {
            pieces.push_back(make_piece(source, cur));
        }
        cur.clear();
        cur.push_back(next_start);
    };

    for (std::size_t s = 0; s + 1 < n; ++s) {
        auto& seg_breaks = breaks[s];
        std::sort(seg_breaks.begin(), seg_breaks.end());
        const LD seg_len = cum[s + 1] - cum[s];
        const LD t_eps = seg_len > 0.0L ? std::min(0.5L, coord_tol / seg_len) : 0.5L;
        const Vertex& a = source.vertices[s];
        const Vertex& b = source.vertices[s + 1];
        bool ended_at_b = false;
        for (const LD t : seg_breaks) {
            if (t <= t_eps) {
                // Cut at vertex s (already the last vertex of the current piece).
                if (cur.size() >= 2) finish_piece(a);
            } else if (t >= 1.0L - t_eps) {
                // Cut at vertex s + 1.
                cur.push_back(b);
                finish_piece(b);
                ended_at_b = true;
                break;  // any further cut is at the same vertex (deduplicated)
            } else {
                // Cut inside the segment: exact position + linearly interpolated Z.
                Vertex p;
                p.x = static_cast<double>(static_cast<LD>(a.x) +
                                          t * (static_cast<LD>(b.x) - static_cast<LD>(a.x)));
                p.y = static_cast<double>(static_cast<LD>(a.y) +
                                          t * (static_cast<LD>(b.y) - static_cast<LD>(a.y)));
                p.z = source.has_z
                          ? static_cast<double>(static_cast<LD>(a.z) +
                                                t * (static_cast<LD>(b.z) - static_cast<LD>(a.z)))
                          : 0.0;
                cur.push_back(p);
                finish_piece(p);
            }
        }
        if (!ended_at_b) cur.push_back(b);
    }
    if (cur.size() >= 2 && !all_same_xy(cur)) pieces.push_back(make_piece(source, cur));
    if (pieces.empty()) return single();
    return pieces;
}

}  // namespace

// =============================================================================
//  1. Connect Polylines
// =============================================================================

Result<PolylineFeature> connect_polylines(std::span<const PolylineFeature> polylines,
                                          ConnectOptions options) {
    if (polylines.size() < 2) {
        return invalid<PolylineFeature>("connect polylines requires at least 2 polylines");
    }
    if (!finite(options.merge_tolerance) || options.merge_tolerance < 0.0) {
        return invalid<PolylineFeature>("merge tolerance must be finite and >= 0");
    }

    const bool has_z = polylines.front().has_z;
    for (std::size_t i = 0; i < polylines.size(); ++i) {
        const PolylineFeature& pl = polylines[i];
        const std::string detail = "polyline index " + std::to_string(i);
        if (pl.vertices.size() < 2) {
            return invalid<PolylineFeature>("polyline requires at least 2 vertices", detail);
        }
        if (!valid_vertices(pl.vertices, pl.has_z)) {
            return invalid<PolylineFeature>("polyline has a non-finite coordinate", detail);
        }
        if (pl.has_z != has_z) {
            return invalid<PolylineFeature>(
                "3D polylines cannot be connected to 2D or spline polylines", detail);
        }
        if (pl.has_z && pl.is_spline) {
            return invalid<PolylineFeature>(
                "3D spline polylines cannot be connected to other polylines", detail);
        }
    }

    std::vector<Chain> chains;
    chains.reserve(polylines.size());
    for (const PolylineFeature& pl : polylines) {
        chains.push_back(Chain{pl.vertices});
    }

    const LD merge_tol = static_cast<LD>(options.merge_tolerance);

    // Repeatedly merge the globally closest endpoint pair until one chain remains.
    while (chains.size() > 1) {
        LD best = std::numeric_limits<LD>::infinity();
        std::size_t best_i = 0;
        std::size_t best_j = 1;
        std::size_t best_ei = 0;  // 0 = front endpoint, 1 = back endpoint
        std::size_t best_ej = 0;
        for (std::size_t i = 0; i < chains.size(); ++i) {
            const auto& vi = chains[i].verts;
            for (std::size_t j = i + 1; j < chains.size(); ++j) {
                const auto& vj = chains[j].verts;
                for (std::size_t ei = 0; ei < 2; ++ei) {
                    const Vertex& a = vi[ei == 0 ? 0 : vi.size() - 1];
                    for (std::size_t ej = 0; ej < 2; ++ej) {
                        const Vertex& b = vj[ej == 0 ? 0 : vj.size() - 1];
                        const LD d = endpoint_distance(a, b);
                        if (d < best) {
                            best = d;
                            best_i = i;
                            best_j = j;
                            best_ei = ei;
                            best_ej = ej;
                        }
                    }
                }
            }
        }

        std::vector<Vertex> a_verts = std::move(chains[best_i].verts);
        std::vector<Vertex> b_verts = std::move(chains[best_j].verts);
        // Orient A so the joined endpoint is at the back, B so it is at the front.
        if (best_ei == 0) std::reverse(a_verts.begin(), a_verts.end());
        if (best_ej == 1) std::reverse(b_verts.begin(), b_verts.end());

        std::vector<Vertex> merged;
        merged.reserve(a_verts.size() + b_verts.size());
        if (best <= merge_tol) {
            // Coincident endpoints merge into ONE join vertex at the midpoint;
            // for 3D polylines the join Z is linearly interpolated between the
            // two endpoint Z values (t = 0.5 => the mean).
            Vertex join;
            join.x = static_cast<double>(0.5L * (static_cast<LD>(a_verts.back().x) +
                                                 static_cast<LD>(b_verts.front().x)));
            join.y = static_cast<double>(0.5L * (static_cast<LD>(a_verts.back().y) +
                                                 static_cast<LD>(b_verts.front().y)));
            join.z = has_z ? static_cast<double>(0.5L * (static_cast<LD>(a_verts.back().z) +
                                                         static_cast<LD>(b_verts.front().z)))
                           : 0.0;
            merged.insert(merged.end(), a_verts.begin(), a_verts.end() - 1);
            merged.push_back(join);
            merged.insert(merged.end(), b_verts.begin() + 1, b_verts.end());
        } else {
            // Farther endpoints are not merged: both keep their own Z and a
            // straight connector segment joins them.
            merged.insert(merged.end(), a_verts.begin(), a_verts.end());
            merged.insert(merged.end(), b_verts.begin(), b_verts.end());
        }

        chains[best_i].verts = std::move(merged);
        chains.erase(chains.begin() + static_cast<std::ptrdiff_t>(best_j));
    }

    PolylineFeature out;
    out.id = result_polyline_name(polylines.front().id, has_z);
    out.vertices = std::move(chains.front().verts);
    out.has_z = has_z;
    out.is_spline = false;
    if (!has_z) {
        for (Vertex& v : out.vertices) v.z = 0.0;
    }
    out.attributes = polylines.front().attributes;
    return out;
}

// =============================================================================
//  2. Break Polyline
// =============================================================================

Result<std::vector<PolylineFeature>> break_polyline(const PolylineFeature& polyline, double x,
                                                    double y) {
    if (polyline.vertices.size() < 2) {
        return invalid<std::vector<PolylineFeature>>("polyline requires at least 2 vertices");
    }
    if (!valid_vertices(polyline.vertices, polyline.has_z)) {
        return invalid<std::vector<PolylineFeature>>("polyline has a non-finite coordinate");
    }
    if (!finite(x) || !finite(y)) {
        return invalid<std::vector<PolylineFeature>>("break point must be finite");
    }

    const std::size_t n = polyline.vertices.size();
    LD best_dist = std::numeric_limits<LD>::infinity();
    std::size_t best_seg = 0;
    LD best_t = 0.0L;
    for (std::size_t s = 0; s + 1 < n; ++s) {
        const Vertex& a = polyline.vertices[s];
        const Vertex& b = polyline.vertices[s + 1];
        const LD dx = static_cast<LD>(b.x) - static_cast<LD>(a.x);
        const LD dy = static_cast<LD>(b.y) - static_cast<LD>(a.y);
        const LD len2 = dx * dx + dy * dy;
        LD t = 0.0L;
        if (len2 > 0.0L) {
            t = ((static_cast<LD>(x) - static_cast<LD>(a.x)) * dx +
                 (static_cast<LD>(y) - static_cast<LD>(a.y)) * dy) /
                len2;
            t = std::clamp(t, 0.0L, 1.0L);
        }
        const LD px = static_cast<LD>(a.x) + t * dx;
        const LD py = static_cast<LD>(a.y) + t * dy;
        const LD dist = std::hypot(static_cast<LD>(x) - px, static_cast<LD>(y) - py);
        // Strict '<' keeps the earliest segment on ties (deterministic).
        if (dist < best_dist) {
            best_dist = dist;
            best_seg = s;
            best_t = t;
        }
    }

    LD scale = coordinate_scale(polyline.vertices);
    scale = std::max(scale, std::fabs(static_cast<LD>(x)));
    scale = std::max(scale, std::fabs(static_cast<LD>(y)));
    const LD coord_tol = kGeomRelTol * scale;

    const SplitPos pos{best_seg, static_cast<double>(best_t)};
    return split_polyline(polyline, std::span<const SplitPos>(&pos, 1), coord_tol);
}

Result<std::vector<PolylineFeature>> break_polyline(const PolylineFeature& polyline,
                                                    Point2D point) {
    return break_polyline(polyline, point.x, point.y);
}

Result<std::vector<PolylineFeature>> break_polyline_at_vertex(const PolylineFeature& polyline,
                                                              std::size_t vertex_index) {
    if (polyline.vertices.size() < 2) {
        return invalid<std::vector<PolylineFeature>>("polyline requires at least 2 vertices");
    }
    if (!valid_vertices(polyline.vertices, polyline.has_z)) {
        return invalid<std::vector<PolylineFeature>>("polyline has a non-finite coordinate");
    }
    if (vertex_index >= polyline.vertices.size()) {
        return invalid<std::vector<PolylineFeature>>("vertex index out of range",
                                                     "index " + std::to_string(vertex_index));
    }

    const LD coord_tol = kGeomRelTol * coordinate_scale(polyline.vertices);
    // Break at the end of the segment ending at `vertex_index` (segment
    // vertex_index - 1, t = 1). For index 0 this is the start vertex, which the
    // splitter ignores => single unchanged copy.
    const std::size_t seg = vertex_index == 0 ? 0 : vertex_index - 1;
    const double t = vertex_index == 0 ? 0.0 : 1.0;
    const SplitPos pos{seg, t};
    return split_polyline(polyline, std::span<const SplitPos>(&pos, 1), coord_tol);
}

// =============================================================================
//  3. Intersection Points
// =============================================================================

Result<std::vector<IntersectionPoint>> compute_intersections(std::span<const Curve> curves) {
    for (std::size_t i = 0; i < curves.size(); ++i) {
        auto check = validate_curve(curves[i], i);
        if (!check) {
            return Result<std::vector<IntersectionPoint>>(check.error());
        }
    }

    LD scale = 1.0L;
    for (const Curve& c : curves) scale = std::max(scale, coordinate_scale(c.vertices));
    const LD coord_tol = kGeomRelTol * scale;

    std::vector<IntersectionPoint> out;
    PointDeduper deduper(coord_tol);

    for (std::size_t i = 0; i < curves.size(); ++i) {
        for (std::size_t j = i + 1; j < curves.size(); ++j) {
            const std::vector<RawHit> hits = intersect_curve_pair(curves[i], curves[j], coord_tol);
            for (const RawHit& h : hits) {
                if (!deduper.try_add(h.x, h.y)) continue;
                IntersectionPoint ip;
                ip.x = h.x;
                ip.y = h.y;
                ip.z = h.z;
                ip.has_z = h.has_z;
                ip.object_a = i;
                ip.object_b = j;
                ip.segment_a = h.seg_a;
                ip.segment_b = h.seg_b;
                ip.t_a = h.t_a;
                ip.t_b = h.t_b;
                out.push_back(ip);
            }
        }
    }
    return out;
}

Result<std::vector<PointFeature>> intersection_points(std::span<const Curve> curves) {
    auto hits = compute_intersections(curves);
    if (!hits) {
        return Result<std::vector<PointFeature>>(hits.error());
    }
    std::vector<PointFeature> points;
    points.reserve(hits->size());
    for (const IntersectionPoint& ip : *hits) {
        if (ip.has_z) {
            auto p = make_point3d(Point3D{ip.x, ip.y, ip.z});
            if (!p) return Result<std::vector<PointFeature>>(p.error());
            points.push_back(std::move(*p));
        } else {
            auto p = make_point(Point2D{ip.x, ip.y});
            if (!p) return Result<std::vector<PointFeature>>(p.error());
            points.push_back(std::move(*p));
        }
    }
    return points;
}

Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolylineFeature> polylines) {
    std::vector<Curve> curves;
    curves.reserve(polylines.size());
    for (const PolylineFeature& pl : polylines) curves.push_back(Curve::from_polyline(pl));
    return intersection_points(std::span<const Curve>(curves));
}

Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolylineFeature> polylines, std::span<const PolygonFeature> polygons) {
    std::vector<Curve> curves;
    curves.reserve(polylines.size() + polygons.size());
    for (const PolylineFeature& pl : polylines) curves.push_back(Curve::from_polyline(pl));
    for (const PolygonFeature& pg : polygons) curves.push_back(Curve::from_polygon(pg));
    return intersection_points(std::span<const Curve>(curves));
}

Result<std::vector<PointFeature>> intersection_points(
    std::span<const PolygonFeature> polygons) {
    std::vector<Curve> curves;
    curves.reserve(polygons.size());
    for (const PolygonFeature& pg : polygons) curves.push_back(Curve::from_polygon(pg));
    return intersection_points(std::span<const Curve>(curves));
}

// =============================================================================
//  4. Break at Intersections
// =============================================================================

Result<BrokenPolylines> break_at_intersections(std::span<const PolylineFeature> targets,
                                               std::span<const PolylineFeature> crossing_polylines,
                                               std::span<const PolygonFeature> crossing_polygons) {
    // Validate and collect the crossing curves.
    std::vector<Curve> crossing;
    crossing.reserve(crossing_polylines.size() + crossing_polygons.size());
    for (std::size_t i = 0; i < crossing_polylines.size(); ++i) {
        const PolylineFeature& pl = crossing_polylines[i];
        if (pl.vertices.size() < 2) {
            return invalid<BrokenPolylines>("crossing polyline requires at least 2 vertices",
                                            "polyline index " + std::to_string(i));
        }
        if (!valid_vertices(pl.vertices, pl.has_z)) {
            return invalid<BrokenPolylines>("crossing polyline has a non-finite coordinate",
                                            "polyline index " + std::to_string(i));
        }
        crossing.push_back(Curve::from_polyline(pl));
    }
    for (std::size_t i = 0; i < crossing_polygons.size(); ++i) {
        const PolygonFeature& pg = crossing_polygons[i];
        const std::string detail = "polygon index " + std::to_string(i);
        if (pg.vertices.size() < 3) {
            return invalid<BrokenPolylines>("crossing polygon requires at least 3 vertices",
                                            detail);
        }
        if (!valid_vertices(pg.vertices, pg.has_z)) {
            return invalid<BrokenPolylines>("crossing polygon has a non-finite coordinate", detail);
        }
        crossing.push_back(Curve::from_polygon(pg));
    }
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const PolylineFeature& target = targets[i];
        const std::string detail = "target index " + std::to_string(i);
        if (target.vertices.size() < 2) {
            return invalid<BrokenPolylines>("target polyline requires at least 2 vertices", detail);
        }
        if (!valid_vertices(target.vertices, target.has_z)) {
            return invalid<BrokenPolylines>("target polyline has a non-finite coordinate", detail);
        }
    }

    LD scale = 1.0L;
    for (const PolylineFeature& target : targets) {
        scale = std::max(scale, coordinate_scale(target.vertices));
    }
    for (const Curve& c : crossing) scale = std::max(scale, coordinate_scale(c.vertices));
    const LD coord_tol = kGeomRelTol * scale;

    BrokenPolylines out;
    for (std::size_t ti = 0; ti < targets.size(); ++ti) {
        const PolylineFeature& target = targets[ti];
        const Curve target_curve = Curve::from_polyline(target);

        std::vector<SplitPos> cuts;
        for (const Curve& c : crossing) {
            const std::vector<RawHit> hits = intersect_curve_pair(target_curve, c, coord_tol);
            for (const RawHit& h : hits) {
                cuts.push_back(SplitPos{h.seg_a, h.t_a});
            }
        }

        auto pieces = split_polyline(target, std::span<const SplitPos>(cuts), coord_tol);
        if (!pieces) return Result<BrokenPolylines>(pieces.error());
        for (PolylineFeature& piece : *pieces) {
            out.pieces.push_back(std::move(piece));
            out.source.push_back(ti);
        }
    }
    return out;
}

Result<std::vector<PolylineFeature>> break_polyline_at_intersections(
    const PolylineFeature& target, std::span<const PolylineFeature> crossing_polylines,
    std::span<const PolygonFeature> crossing_polygons) {
    const std::span<const PolylineFeature> targets(&target, 1);
    auto broken = break_at_intersections(targets, crossing_polylines, crossing_polygons);
    if (!broken) {
        return Result<std::vector<PolylineFeature>>(broken.error());
    }
    return std::move(broken->pieces);
}

}  // namespace gs::geom
