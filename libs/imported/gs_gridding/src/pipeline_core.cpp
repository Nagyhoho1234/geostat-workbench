// =============================================================================
//  gs/gridding/src/pipeline_core.cpp — implementation of T-033 pipeline core.
// =============================================================================

#include "pipeline_core.hpp"

#include "../../gs_geom/src/triangulation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
// GW-ADAPT (ebaaf2b: apply_duplicate_policy)
#include <unordered_map>
#include <limits>
#include <numbers>
#include <queue>
#include <utility>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gs::gridding {

namespace {

constexpr double kEps = 1e-12;

inline double cross2(Point2D a, Point2D b) noexcept { return a.x * b.y - a.y * b.x; }
inline Point2D sub(Point2D a, Point2D b) noexcept { return Point2D{a.x - b.x, a.y - b.y}; }

// Sign of a cross product with a tolerance scaled to the magnitudes involved.
inline int orient(Point2D a, Point2D b, Point2D c) noexcept {
    const double v = cross2(sub(b, a), sub(c, a));
    const double scale = std::abs(b.x - a.x) + std::abs(b.y - a.y)
                       + std::abs(c.x - a.x) + std::abs(c.y - a.y) + 1.0;
    if (v > kEps * scale) return 1;
    if (v < -kEps * scale) return -1;
    return 0;
}

inline bool on_segment(Point2D a, Point2D b, Point2D p) noexcept {
    if (orient(a, b, p) != 0) return false;
    return p.x >= std::min(a.x, b.x) - kEps && p.x <= std::max(a.x, b.x) + kEps
        && p.y >= std::min(a.y, b.y) - kEps && p.y <= std::max(a.y, b.y) + kEps;
}

// Distance from p to segment ab.
double point_segment_distance(Point2D p, Point2D a, Point2D b) noexcept {
    const double vx = b.x - a.x;
    const double vy = b.y - a.y;
    const double len2 = vx * vx + vy * vy;
    if (len2 <= 0.0) {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    double t = ((p.x - a.x) * vx + (p.y - a.y) * vy) / len2;
    t = std::clamp(t, 0.0, 1.0);
    const double qx = a.x + t * vx;
    const double qy = a.y + t * vy;
    return std::hypot(p.x - qx, p.y - qy);
}

// Iterates over the segments of a polyline, calling fn(a, b).
template <typename Fn>
void for_each_segment(const ConstraintLine& line, Fn&& fn) {
    const size_t n = line.vertices.size();
    if (n < 2) return;
    for (size_t i = 0; i + 1 < n; ++i) {
        fn(line.vertices[i], line.vertices[i + 1]);
    }
    if (line.closed && n >= 3) {
        fn(line.vertices[n - 1], line.vertices[0]);
    }
}

// Proper interior crossing between segments ab and cd (no shared endpoints).
bool proper_crossing(Point2D a, Point2D b, Point2D c, Point2D d) noexcept {
    const int o1 = orient(a, b, c);
    const int o2 = orient(a, b, d);
    const int o3 = orient(c, d, a);
    const int o4 = orient(c, d, b);
    return o1 * o2 < 0 && o3 * o4 < 0;
}

} // namespace

// =============================================================================
//  1. Preprocess
// =============================================================================
Result<PreprocessStats> preprocess_points(std::span<const PipelinePoint> in,
                                          const PreprocessConfig& cfg,
                                          std::vector<PipelinePoint>& out) {
    if (cfg.remove_duplicates && cfg.duplicate_tolerance < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "duplicate_tolerance must be >= 0");
    }
    if (cfg.clip_to_bounds) {
        if (!(cfg.bounds.xmax >= cfg.bounds.xmin) || !(cfg.bounds.ymax >= cfg.bounds.ymin)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "preprocess bounds must satisfy xmax>=xmin and ymax>=ymin");
        }
    }
    if (cfg.clamp_z && !(cfg.z_clamp_min <= cfg.z_clamp_max)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "z_clamp_min must be <= z_clamp_max");
    }

    PreprocessStats stats;
    stats.input_count = in.size();
    std::vector<PipelinePoint> result;
    result.reserve(in.size());

    bool have_input_z = false;
    double in_zmin = 0.0, in_zmax = 0.0;
    bool have_out_z = false;
    double out_zmin = 0.0, out_zmax = 0.0;

    // Hash-grid duplicate lookup: cell size >= tolerance (and scaled against
    // coordinate span so floor((x - x0) / cell) can never overflow int64 even
    // for UTM coordinates with tol = 1e-12). Only the 3x3 neighbouring cells
    // can contain a duplicate because cell >= tol.
    const double tol = cfg.remove_duplicates ? cfg.duplicate_tolerance : 0.0;
    double ref_x = 0.0, ref_y = 0.0;
    double span = 0.0;
    if (cfg.remove_duplicates) {
        double xmin = std::numeric_limits<double>::infinity();
        double xmax = -std::numeric_limits<double>::infinity();
        double ymin = std::numeric_limits<double>::infinity();
        double ymax = -std::numeric_limits<double>::infinity();
        for (const PipelinePoint& p : in) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) continue;
            xmin = std::min(xmin, p.x);
            xmax = std::max(xmax, p.x);
            ymin = std::min(ymin, p.y);
            ymax = std::max(ymax, p.y);
        }
        if (std::isfinite(xmin) && std::isfinite(ymin)) {
            ref_x = xmin;
            ref_y = ymin;
            span = std::max(xmax - xmin, ymax - ymin);
        }
    }
    const double cell = tol > 0.0 ? std::max(tol, span * 1e-12) : std::max(span * 1e-6, 1.0);
    auto hash_cell = [](long long x, long long y) -> size_t {
        const uint64_t hx = static_cast<uint64_t>(x) * 0x9E3779B97F4A7C15ULL;
        const uint64_t hy = static_cast<uint64_t>(y) * 0xC2B2AE3D27D4EB4FULL;
        return static_cast<size_t>(hx ^ (hy + (hx << 6) + (hx >> 2)));
    };
    size_t nbuckets = 1024;
    if (cfg.remove_duplicates) {
        const size_t target = in.size() < (size_t{1} << 23) ? in.size() * 2 : (size_t{1} << 24);
        while (nbuckets < target && nbuckets < (size_t{1} << 24)) nbuckets <<= 1;
    }
    const size_t bucket_mask = nbuckets - 1;
    std::vector<std::vector<size_t>> buckets;
    if (cfg.remove_duplicates) buckets.resize(nbuckets);
    auto bucket_of = [&](long long x, long long y) -> size_t {
        return hash_cell(x, y) & bucket_mask;
    };

    for (const PipelinePoint& p : in) {
        if (cfg.remove_nonfinite &&
            (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))) {
            ++stats.dropped_nonfinite;
            continue;
        }
        if (!std::isfinite(p.z)) {
            ++stats.dropped_nonfinite;
            continue;
        }
        if (!have_input_z) {
            in_zmin = in_zmax = p.z;
            have_input_z = true;
        } else {
            in_zmin = std::min(in_zmin, p.z);
            in_zmax = std::max(in_zmax, p.z);
        }
        if (cfg.clip_to_bounds &&
            (p.x < cfg.bounds.xmin - kEps || p.x > cfg.bounds.xmax + kEps ||
             p.y < cfg.bounds.ymin - kEps || p.y > cfg.bounds.ymax + kEps)) {
            ++stats.dropped_outside;
            continue;
        }
        if (cfg.remove_duplicates) {
            const long long cx = static_cast<long long>(std::floor((p.x - ref_x) / cell));
            const long long cy = static_cast<long long>(std::floor((p.y - ref_y) / cell));
            bool duplicate = false;
            for (long long dx = -1; dx <= 1 && !duplicate; ++dx) {
                for (long long dy = -1; dy <= 1 && !duplicate; ++dy) {
                    const size_t b = bucket_of(cx + dx, cy + dy);
                    for (size_t idx : buckets[b]) {
                        const PipelinePoint& q = result[idx];
                        const double d = std::hypot(p.x - q.x, p.y - q.y);
                        if (tol > 0.0 ? (d <= tol) : (d == 0.0)) {
                            duplicate = true;
                            break;
                        }
                    }
                }
            }
            if (duplicate) {
                ++stats.dropped_duplicates;
                continue;
            }
            PipelinePoint out_p{p.x, p.y, p.z};
            result.push_back(out_p);
            const size_t new_idx = result.size() - 1;
            buckets[bucket_of(cx, cy)].push_back(new_idx);
        } else {
            result.push_back(p);
        }
    }

    // Validate log10 positivity AFTER clip_to_bounds / nonfinite / duplicate filtering
    // so dropped out-of-bounds points never reject the surviving subset, while
    // leaving `out` untouched on error.
    if (cfg.apply_log10) {
        for (const PipelinePoint& p : result) {
            if (!(p.z > 0.0) || !std::isfinite(p.z)) {
                return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                            "log10 Z transform requires strictly positive z",
                                            "z=" + std::to_string(p.z));
            }
        }
    }

    for (PipelinePoint& p : result) {
        if (cfg.apply_log10) p.z = std::log10(p.z);
        if (cfg.clamp_z) {
            const double clamped = std::clamp(p.z, cfg.z_clamp_min, cfg.z_clamp_max);
            if (clamped != p.z) {
                p.z = clamped;
                ++stats.clamped_count;
            }
        }
        if (!have_out_z) {
            out_zmin = out_zmax = p.z;
            have_out_z = true;
        } else {
            out_zmin = std::min(out_zmin, p.z);
            out_zmax = std::max(out_zmax, p.z);
        }
    }
    stats.output_count = result.size();
    stats.z_input_min = in_zmin;
    stats.z_input_max = in_zmax;
    stats.z_output_min = have_out_z ? out_zmin : 0.0;
    stats.z_output_max = have_out_z ? out_zmax : 0.0;

    out = std::move(result);
    return stats;
}

Result<void> apply_log10_z(std::vector<PipelinePoint>& pts) {
    for (const PipelinePoint& p : pts) {
        if (!(p.z > 0.0) || !std::isfinite(p.z)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "log10 Z transform requires strictly positive finite z");
        }
    }
    for (PipelinePoint& p : pts) p.z = std::log10(p.z);
    return gs::core::ok_result();
}

Result<void> apply_inverse_log10_z(std::vector<PipelinePoint>& pts) {
    for (const PipelinePoint& p : pts) {
        if (!std::isfinite(p.z)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "inverse log10 requires finite z");
        }
    }
    for (PipelinePoint& p : pts) p.z = std::pow(10.0, p.z);
    return gs::core::ok_result();
}

Result<size_t> clamp_z_points(std::span<PipelinePoint> pts, double lo, double hi) {
    if (!(lo <= hi) || !std::isfinite(lo) || !std::isfinite(hi)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "clamp bounds must be finite and lo <= hi");
    }
    size_t count = 0;
    for (PipelinePoint& p : pts) {
        if (!std::isfinite(p.z)) continue;
        const double c = std::clamp(p.z, lo, hi);
        if (c != p.z) {
            p.z = c;
            ++count;
        }
    }
    return count;
}

Result<size_t> clamp_z_grid(Grid2D& grid, double lo, double hi) {
    if (!(lo <= hi) || !std::isfinite(lo) || !std::isfinite(hi)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "clamp bounds must be finite and lo <= hi");
    }
    size_t count = 0;
    for (double& v : grid.z) {
        if (gs::core::is_nodata(v)) continue;
        if (!std::isfinite(v)) continue;
        const double c = std::clamp(v, lo, hi);
        if (c != v) {
            v = c;
            ++count;
        }
    }
    if (count > 0) grid.recompute_extents();
    return count;
}

// =============================================================================
//  2. Ellipse sector search
// =============================================================================
int ellipse_sector_of(double local_x, double local_y, double semi_major,
                      double semi_minor, int sectors) noexcept {
    if (sectors <= 1) return 0;
    const double ux = local_x / semi_major;
    const double uy = local_y / semi_minor;
    double angle = std::atan2(uy, ux);
    if (angle < 0.0) angle += 2.0 * std::numbers::pi;
    if (angle >= 2.0 * std::numbers::pi) angle = 0.0;
    int s = static_cast<int>(angle / (2.0 * std::numbers::pi) * sectors);
    if (s < 0) s = 0;
    if (s >= sectors) s = sectors - 1;
    return s;
}

Result<SpatialIndex2D> SpatialIndex2D::build(std::span<const PipelinePoint> points) {
    SpatialIndex2D idx;
    idx.points_.assign(points.begin(), points.end());
    if (idx.points_.empty()) return idx;
    idx.perm_.resize(idx.points_.size());
    for (size_t i = 0; i < idx.perm_.size(); ++i) idx.perm_[i] = i;
    idx.nodes_.reserve(idx.points_.size() * 2);
    idx.root_ = idx.build_node(0, idx.points_.size(), 0);
    return idx;
}

// GW-ADAPT (Gridding Studio ebaaf2b: duplicate policy, not exposed by the Workbench services)
std::vector<PipelinePoint> apply_duplicate_policy(std::span<const PipelinePoint> pts,
                                                  const DuplicateConfig& cfg) {
    if (cfg.policy == DuplicatePolicy::KeepAll) return {pts.begin(), pts.end()};
    const double xt = (std::isfinite(cfg.x_tolerance) && cfg.x_tolerance > 0.0) ? cfg.x_tolerance : 0.0;
    const double yt = (std::isfinite(cfg.y_tolerance) && cfg.y_tolerance > 0.0) ? cfg.y_tolerance : 0.0;
    // Bucket key per axis: cell index for a tolerance > 0, else the exact value.
    auto key_of = [](double v, double tol) -> int64_t {
        if (tol > 0.0) return static_cast<int64_t>(std::floor(v / tol));
        int64_t bits = 0;
        const double vv = (v == 0.0) ? 0.0 : v;  // fold -0 into +0
        std::memcpy(&bits, &vv, sizeof bits);
        return bits;
    };
    struct KeyHash {
        size_t operator()(const std::pair<int64_t, int64_t>& k) const noexcept {
            uint64_t h = static_cast<uint64_t>(k.first) * 0x9E3779B97F4A7C15ULL;
            h ^= static_cast<uint64_t>(k.second) + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    std::unordered_map<std::pair<int64_t, int64_t>, std::vector<size_t>, KeyHash> buckets;
    std::vector<std::vector<size_t>> groups;  // members in input order
    std::vector<size_t> rep;                  // first member of each group
    const int sx = xt > 0.0 ? 1 : 0;
    const int sy = yt > 0.0 ? 1 : 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        const PipelinePoint& p = pts[i];
        const int64_t kx = key_of(p.x, xt);
        const int64_t ky = key_of(p.y, yt);
        size_t found = groups.size();
        for (int ox = -sx; ox <= sx && found == groups.size(); ++ox) {
            for (int oy = -sy; oy <= sy && found == groups.size(); ++oy) {
                auto it = buckets.find({kx + ox, ky + oy});
                if (it == buckets.end()) continue;
                for (size_t g : it->second) {
                    const PipelinePoint& r = pts[rep[g]];
                    if (std::abs(p.x - r.x) <= xt && std::abs(p.y - r.y) <= yt) {
                        found = g;
                        break;
                    }
                }
            }
        }
        if (found == groups.size()) {
            buckets[{kx, ky}].push_back(groups.size());
            groups.push_back({i});
            rep.push_back(i);
        } else {
            groups[found].push_back(i);
        }
    }
    std::vector<PipelinePoint> out;
    out.reserve(groups.size());
    for (const std::vector<size_t>& g : groups) {
        if (g.size() == 1) {
            out.push_back(pts[g[0]]);
            continue;
        }
        switch (cfg.policy) {
            case DuplicatePolicy::DeleteAll: break;
            case DuplicatePolicy::First: out.push_back(pts[g.front()]); break;
            case DuplicatePolicy::Last: out.push_back(pts[g.back()]); break;
            case DuplicatePolicy::Average: {
                double ax = 0.0, ay = 0.0, az = 0.0;
                for (size_t i : g) {
                    ax += pts[i].x;
                    ay += pts[i].y;
                    az += pts[i].z;
                }
                const double m = static_cast<double>(g.size());
                PipelinePoint q = pts[g.front()];
                q.x = ax / m;
                q.y = ay / m;
                q.z = az / m;
                out.push_back(q);
                break;
            }
            case DuplicatePolicy::KeepAll:
                for (size_t i : g) out.push_back(pts[i]);
                break;
        }
    }
    return out;
}

// GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
void SpatialIndex2D::set_xy_tie_break(bool on) {
    tie_rank_.clear();
    if (!on || points_.empty()) return;
    std::vector<size_t> order(points_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [this](size_t a, size_t b) {
        if (points_[a].x != points_[b].x) return points_[a].x < points_[b].x;
        return points_[a].y < points_[b].y;
    });
    tie_rank_.resize(points_.size());
    for (size_t r = 0; r < order.size(); ++r) tie_rank_[order[r]] = r;
}

int SpatialIndex2D::build_node(size_t begin, size_t end, int depth) {
    Node node;
    node.begin = begin;
    node.end = end;
    node.xmin = node.xmax = points_[perm_[begin]].x;
    node.ymin = node.ymax = points_[perm_[begin]].y;
    for (size_t i = begin + 1; i < end; ++i) {
        const PipelinePoint& q = points_[perm_[i]];
        node.xmin = std::min(node.xmin, q.x);
        node.xmax = std::max(node.xmax, q.x);
        node.ymin = std::min(node.ymin, q.y);
        node.ymax = std::max(node.ymax, q.y);
    }
    const int my_index = static_cast<int>(nodes_.size());
    nodes_.push_back(node);

    constexpr size_t kLeafSize = 8;
    if (end - begin <= kLeafSize || depth > 48) {
        return my_index;
    }
    const bool split_x = (node.xmax - node.xmin) >= (node.ymax - node.ymin);
    const size_t mid = begin + (end - begin) / 2;
    std::nth_element(perm_.begin() + static_cast<std::ptrdiff_t>(begin),
                     perm_.begin() + static_cast<std::ptrdiff_t>(mid),
                     perm_.begin() + static_cast<std::ptrdiff_t>(end),
                     [this, split_x](size_t a, size_t b) {
                         return split_x ? (points_[a].x < points_[b].x)
                                        : (points_[a].y < points_[b].y);
                     });
    const int left = build_node(begin, mid, depth + 1);
    const int right = build_node(mid, end, depth + 1);
    nodes_[static_cast<size_t>(my_index)].left = left;
    nodes_[static_cast<size_t>(my_index)].right = right;
    return my_index;
}

void SpatialIndex2D::collect(int node_idx, Point2D center, double a, double b,
                             double c_rot, double s_rot, double dmax,
                             double box_xmin, double box_xmax,
                             double box_ymin, double box_ymax,
                             std::vector<NeighborHit>& hits) const {
    if (node_idx < 0) return;
    const Node& node = nodes_[static_cast<size_t>(node_idx)];

    // Conservative lower bound of the normalized distance over the node AABB:
    // transform the four AABB corners into the ellipse frame, scale by (a, b)
    // and measure the distance from the origin to the enclosing box.
    double lxmin = std::numeric_limits<double>::infinity();
    double lxmax = -std::numeric_limits<double>::infinity();
    double lymin = std::numeric_limits<double>::infinity();
    double lymax = -std::numeric_limits<double>::infinity();
    const double xs[2] = {node.xmin, node.xmax};
    const double ys[2] = {node.ymin, node.ymax};
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            const double dx = xs[ix] - center.x;
            const double dy = ys[iy] - center.y;
            const double lx = (c_rot * dx + s_rot * dy) / a;
            const double ly = (-s_rot * dx + c_rot * dy) / b;
            lxmin = std::min(lxmin, lx);
            lxmax = std::max(lxmax, lx);
            lymin = std::min(lymin, ly);
            lymax = std::max(lymax, ly);
        }
    }
    double ex = 0.0;
    if (lxmin > 0.0) ex = lxmin;
    else if (lxmax < 0.0) ex = -lxmax;
    double ey = 0.0;
    if (lymin > 0.0) ey = lymin;
    else if (lymax < 0.0) ey = -lymax;
    const double box_min_nd = std::hypot(ex, ey);
    if (box_min_nd > dmax) return;

    if (node.left < 0 && node.right < 0) {
        for (size_t i = node.begin; i < node.end; ++i) {
            const size_t pi = perm_[i];
            const double dx = points_[pi].x - center.x;
            const double dy = points_[pi].y - center.y;
            const double lx = c_rot * dx + s_rot * dy;
            const double ly = -s_rot * dx + c_rot * dy;
            const double nd = std::hypot(lx / a, ly / b);
            if (nd > dmax) continue;
            hits.push_back(NeighborHit{pi, 0, nd, lx, ly});
        }
        return;
    }
    collect(node.left, center, a, b, c_rot, s_rot, dmax,
            box_xmin, box_xmax, box_ymin, box_ymax, hits);
    collect(node.right, center, a, b, c_rot, s_rot, dmax,
            box_xmin, box_xmax, box_ymin, box_ymax, hits);
}

Result<std::vector<NeighborHit>> SpatialIndex2D::finish_query(
    const EllipseSectorQuery& q,
    std::vector<NeighborHit>& raw,
    const std::function<bool(const NeighborHit&)>& accept) const {
    const int sectors = q.sectors;
    std::sort(raw.begin(), raw.end(), [this](const NeighborHit& x, const NeighborHit& y) {
        if (x.normalized_distance != y.normalized_distance)
            return x.normalized_distance < y.normalized_distance;
        // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
        return tie_key(x.index) < tie_key(y.index);
    });
    std::vector<int> per_sector(static_cast<size_t>(sectors), 0);
    std::vector<NeighborHit> result;
    result.reserve(std::min(raw.size(), q.max_neighbors));
    for (NeighborHit& h : raw) {
        if (h.normalized_distance == 0.0 && !q.include_center) continue;
        // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
        if (q.surfer_boundary &&
            outside_surfer_boundary(h.local_x, h.local_y,
                                    q.semi_major * q.max_normalized_distance,
                                    q.semi_minor * q.max_normalized_distance)) {
            continue;
        }
        if (accept && !accept(h)) continue;
        const int s = ellipse_sector_of(h.local_x, h.local_y, q.semi_major, q.semi_minor, sectors);
        h.sector = s;
        if (q.max_per_sector > 0 &&
            static_cast<size_t>(per_sector[static_cast<size_t>(s)]) >= q.max_per_sector) {
            continue;
        }
        result.push_back(h);
        ++per_sector[static_cast<size_t>(s)];
        if (result.size() >= q.max_neighbors) break;
    }
    return result;
}

Result<std::vector<NeighborHit>> SpatialIndex2D::query_filtered(
    const EllipseSectorQuery& q,
    const std::function<bool(const NeighborHit&)>& accept) const {
    if (!(q.semi_major > 0.0) || !(q.semi_minor > 0.0) ||
        !std::isfinite(q.semi_major) || !std::isfinite(q.semi_minor)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "ellipse semi-axes must be finite and > 0");
    }
    if (q.semi_minor > q.semi_major * (1.0 + 1e-12)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "semi_minor must be <= semi_major");
    }
    if (q.sectors < 1 || q.sectors > 32) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "sectors must be in [1, 32]");
    }
    if (q.max_neighbors == 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "max_neighbors must be > 0");
    }
    if (!(q.max_normalized_distance > 0.0) || !std::isfinite(q.max_normalized_distance)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "max_normalized_distance must be finite and > 0");
    }
    if (points_.empty()) return std::vector<NeighborHit>{};

    const double c_rot = std::cos(q.rotation_rad);
    const double s_rot = std::sin(q.rotation_rad);
    std::vector<NeighborHit> raw;
    collect(root_, q.center, q.semi_major, q.semi_minor, c_rot, s_rot,
            // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
            q.surfer_boundary ? q.max_normalized_distance * kSurferBoundarySlack
                              : q.max_normalized_distance,
            0, 0, 0, 0, raw);
    return finish_query(q, raw, accept);
}

Result<std::vector<NeighborHit>> SpatialIndex2D::query(const EllipseSectorQuery& q) const {
    return query_filtered(q, {});
}

Result<void> validate_neighbor_limits(std::size_t min_neighbors, std::size_t max_neighbors,
                                      std::string_view method) {
    if (max_neighbors > 0 && max_neighbors < min_neighbors) {
        std::string msg;
        if (!method.empty()) {
            msg.append(method);
            msg += ": ";
        }
        msg += "max_neighbors (" + std::to_string(max_neighbors) +
               ") is smaller than min_neighbors (" + std::to_string(min_neighbors) + ")";
        return gs::core::make_error(
            gs::core::ErrorCode::InvalidArgument, std::move(msg),
            "no node could ever reach the required minimum; use max_neighbors = 0 (no cap) "
            "or max_neighbors >= min_neighbors");
    }
    return gs::core::ok_result();
}

std::vector<std::pair<double, size_t>> SpatialIndex2D::query_knn_aniso(
    Point2D center, size_t k, double rotation_rad, double ratio,
    double max_distance) const {
    std::vector<std::pair<double, size_t>> out;
    if (k == 0 || root_ < 0 || points_.empty()) return out;
    if (!std::isfinite(center.x) || !std::isfinite(center.y)) return out;

    const double c_rot = std::cos(rotation_rad);
    const double s_rot = std::sin(rotation_rad);
    const double rho = ratio >= 1.0 ? ratio : 1.0;
    const double limit = (max_distance > 0.0 && std::isfinite(max_distance))
                             ? max_distance
                             : std::numeric_limits<double>::infinity();

    auto box_min_dist = [&](const Node& node) noexcept -> double {
        double lxmin = std::numeric_limits<double>::infinity();
        double lxmax = -std::numeric_limits<double>::infinity();
        double lymin = std::numeric_limits<double>::infinity();
        double lymax = -std::numeric_limits<double>::infinity();
        const double xs[2] = {node.xmin, node.xmax};
        const double ys[2] = {node.ymin, node.ymax};
        for (int ix = 0; ix < 2; ++ix) {
            for (int iy = 0; iy < 2; ++iy) {
                const double dx = xs[ix] - center.x;
                const double dy = ys[iy] - center.y;
                const double u = c_rot * dx + s_rot * dy;
                const double v = rho * (-s_rot * dx + c_rot * dy);
                if (u < lxmin) lxmin = u;
                if (u > lxmax) lxmax = u;
                if (v < lymin) lymin = v;
                if (v > lymax) lymax = v;
            }
        }
        double ex = 0.0;
        if (lxmin > 0.0) ex = lxmin;
        else if (lxmax < 0.0) ex = -lxmax;
        double ey = 0.0;
        if (lymin > 0.0) ey = lymin;
        else if (lymax < 0.0) ey = -lymax;
        return std::hypot(ex, ey);
    };

    struct HeapEntry {
        double dist;
        size_t index;
        // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
        size_t key;  // tie-break key (index, or the (x, y) rank)
    };
    struct WorseFirst {
        bool operator()(const HeapEntry& a, const HeapEntry& b) const noexcept {
            if (a.dist != b.dist) return a.dist < b.dist;
            return a.key < b.key;
        }
    };
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, WorseFirst> heap;

    auto worse_than_limit = [&](double d) noexcept -> bool {
        if (d > limit) return true;
        if (heap.size() == k && d > heap.top().dist) return true;
        return false;
    };

    // Best-first / branch-and-bound traversal using an explicit stack.
    struct StackItem {
        int node;
        double min_d;
    };
    std::vector<StackItem> stack;
    stack.reserve(64);
    const double root_d = box_min_dist(nodes_[static_cast<size_t>(root_)]);
    if (!worse_than_limit(root_d)) {
        stack.push_back(StackItem{root_, root_d});
    }

    while (!stack.empty()) {
        const StackItem cur = stack.back();
        stack.pop_back();
        if (worse_than_limit(cur.min_d)) continue;

        const Node& node = nodes_[static_cast<size_t>(cur.node)];
        if (node.left < 0 && node.right < 0) {
            for (size_t i = node.begin; i < node.end; ++i) {
                const size_t pi = perm_[i];
                const double dx = points_[pi].x - center.x;
                const double dy = points_[pi].y - center.y;
                const double u = c_rot * dx + s_rot * dy;
                const double v = rho * (-s_rot * dx + c_rot * dy);
                const double d = std::hypot(u, v);
                if (d > limit) continue;
                // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
                const size_t key = tie_key(pi);
                if (heap.size() < k) {
                    heap.push(HeapEntry{d, pi, key});
                } else if (d < heap.top().dist ||
                           (d == heap.top().dist && key < heap.top().key)) {
                    heap.pop();
                    heap.push(HeapEntry{d, pi, key});
                }
            }
            continue;
        }

        const double dl = node.left >= 0
                              ? box_min_dist(nodes_[static_cast<size_t>(node.left)])
                              : std::numeric_limits<double>::infinity();
        const double dr = node.right >= 0
                              ? box_min_dist(nodes_[static_cast<size_t>(node.right)])
                              : std::numeric_limits<double>::infinity();
        // Push farther child first so closer child is popped first.
        if (dl <= dr) {
            if (node.right >= 0 && !worse_than_limit(dr)) stack.push_back(StackItem{node.right, dr});
            if (node.left >= 0 && !worse_than_limit(dl)) stack.push_back(StackItem{node.left, dl});
        } else {
            if (node.left >= 0 && !worse_than_limit(dl)) stack.push_back(StackItem{node.left, dl});
            if (node.right >= 0 && !worse_than_limit(dr)) stack.push_back(StackItem{node.right, dr});
        }
    }

    out.reserve(heap.size());
    while (!heap.empty()) {
        out.emplace_back(heap.top().dist, heap.top().index);
        heap.pop();
    }
    // GW-ADAPT (Gridding Studio ebaaf2b, opt-in Surfer search boundary / (x, y) tie-break)
    if (tie_rank_.empty()) {
        std::sort(out.begin(), out.end());
    } else {
        std::sort(out.begin(), out.end(), [this](const auto& a, const auto& b) {
            if (a.first != b.first) return a.first < b.first;
            return tie_rank_[a.second] < tie_rank_[b.second];
        });
    }
    return out;
}

Result<std::vector<NeighborHit>> SpatialIndex2D::query_impl(const EllipseSectorQuery& q) const {
    auto res = query(q);
    if (!res) return res;
    return res;
}

Result<std::vector<size_t>> SpatialIndex2D::query_radius(Point2D center, double radius) const {
    if (!(radius >= 0.0) || !std::isfinite(radius)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "radius must be finite and >= 0");
    }
    std::vector<size_t> out;
    if (points_.empty()) return out;

    struct Frame { Point2D c; double r; };
    Frame f{center, radius};

    // Iterative stack-based search using AABB pruning.
    std::vector<int> stack;
    if (root_ >= 0) stack.push_back(root_);
    while (!stack.empty()) {
        const int ni = stack.back();
        stack.pop_back();
        const Node& node = nodes_[static_cast<size_t>(ni)];
        const double dx = node.xmin > f.c.x ? node.xmin - f.c.x
                        : (node.xmax < f.c.x ? f.c.x - node.xmax : 0.0);
        const double dy = node.ymin > f.c.y ? node.ymin - f.c.y
                        : (node.ymax < f.c.y ? f.c.y - node.ymax : 0.0);
        if (std::hypot(dx, dy) > f.r) continue;
        if (node.left < 0 && node.right < 0) {
            for (size_t i = node.begin; i < node.end; ++i) {
                const size_t pi = perm_[i];
                if (std::hypot(points_[pi].x - f.c.x, points_[pi].y - f.c.y) <= f.r) {
                    out.push_back(pi);
                }
            }
        } else {
            if (node.left >= 0) stack.push_back(node.left);
            if (node.right >= 0) stack.push_back(node.right);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// =============================================================================
//  3. Fault / breakline visibility
// =============================================================================
bool segments_intersect(Point2D a, Point2D b, Point2D c, Point2D d) noexcept {
    const int o1 = orient(a, b, c);
    const int o2 = orient(a, b, d);
    const int o3 = orient(c, d, a);
    const int o4 = orient(c, d, b);
    if (o1 * o2 < 0 && o3 * o4 < 0) return true;
    if (o1 == 0 && on_segment(a, b, c)) return true;
    if (o2 == 0 && on_segment(a, b, d)) return true;
    if (o3 == 0 && on_segment(c, d, a)) return true;
    if (o4 == 0 && on_segment(c, d, b)) return true;
    return false;
}

double distance_to_polyline(Point2D p, const ConstraintLine& line) noexcept {
    double best = std::numeric_limits<double>::infinity();
    for_each_segment(line, [&](Point2D a, Point2D b) {
        best = std::min(best, point_segment_distance(p, a, b));
    });
    if (!std::isfinite(best) && !line.vertices.empty()) {
        best = std::hypot(p.x - line.vertices[0].x, p.y - line.vertices[0].y);
    }
    return best;
}

bool crossed_by_fault(Point2D p0, Point2D p1,
                      std::span<const ConstraintLine> constraints) noexcept {
    for (const ConstraintLine& line : constraints) {
        if (!line.is_fault) continue;
        bool crossed = false;
        for_each_segment(line, [&](Point2D a, Point2D b) {
            if (!crossed && proper_crossing(p0, p1, a, b)) crossed = true;
        });
        if (crossed) return true;
    }
    return false;
}

bool VisibilityGraph::visible(size_t i, size_t j) const noexcept {
    if (i == j) return true;
    if (i >= adj.size()) return false;
    const std::vector<size_t>& row = adj[i];
    return std::binary_search(row.begin(), row.end(), j);
}

Result<VisibilityGraph> build_visibility_graph(std::span<const PipelinePoint> points,
                                               std::span<const ConstraintLine> constraints,
                                               double max_edge_length) {
    if (max_edge_length < 0.0 || !std::isfinite(max_edge_length)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "max_edge_length must be finite and >= 0");
    }
    VisibilityGraph graph;
    const size_t n = points.size();
    graph.adj.resize(n);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            const double d = std::hypot(points[i].x - points[j].x,
                                        points[i].y - points[j].y);
            if (max_edge_length > 0.0 && d > max_edge_length) continue;
            const Point2D pi{points[i].x, points[i].y};
            const Point2D pj{points[j].x, points[j].y};
            if (crossed_by_fault(pi, pj, constraints)) continue;
            graph.adj[i].push_back(j);
            graph.adj[j].push_back(i);
        }
    }
    for (std::vector<size_t>& row : graph.adj) {
        std::sort(row.begin(), row.end());
        row.erase(std::unique(row.begin(), row.end()), row.end());
    }
    return graph;
}

std::optional<BreaklineHit> nearest_breakline_z(Point2D p,
                                                std::span<const ConstraintLine> constraints,
                                                double tolerance) {
    std::optional<BreaklineHit> best;
    if (!(tolerance >= 0.0)) return best;
    for (size_t li = 0; li < constraints.size(); ++li) {
        const ConstraintLine& line = constraints[li];
        if (line.is_fault || !line.z.has_value()) continue;
        const double d = distance_to_polyline(p, line);
        if (!(d <= tolerance)) continue;
        if (!best.has_value() || line.priority >= best->priority) {
            // ">=" : highest priority wins; on equal priority the later line supersedes the earlier.
            best = BreaklineHit{*line.z, line.priority, li, d};
        }
    }
    return best;
}

size_t supersede_points_by_breaklines(std::span<PipelinePoint> points,
                                      std::span<const ConstraintLine> constraints,
                                      double tolerance,
                                      double* max_vertical_change) {
    size_t changed = 0;
    double max_change = 0.0;
    for (PipelinePoint& p : points) {
        const auto hit = nearest_breakline_z(Point2D{p.x, p.y}, constraints, tolerance);
        if (!hit) continue;
        if (hit->z != p.z) {
            max_change = std::max(max_change, std::abs(hit->z - p.z));
            p.z = hit->z;
            ++changed;
        }
    }
    if (max_vertical_change) *max_vertical_change = max_change;
    return changed;
}

// =============================================================================
//  4. Hull / alpha / polygon mask
// =============================================================================
std::vector<Point2D> convex_hull(std::span<const Point2D> points) {
    std::vector<Point2D> pts(points.begin(), points.end());
    std::sort(pts.begin(), pts.end(), [](const Point2D& a, const Point2D& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });
    pts.erase(std::unique(pts.begin(), pts.end(), [](const Point2D& a, const Point2D& b) {
        return a.x == b.x && a.y == b.y;
    }), pts.end());
    if (pts.size() < 3) return pts;

    // Remove points that are bitwise duplicates within eps to avoid degeneracies.
    std::vector<Point2D> hull;
    hull.reserve(pts.size() * 2);
    for (const Point2D& p : pts) {
        while (hull.size() >= 2 &&
               orient(hull[hull.size() - 2], hull[hull.size() - 1], p) <= 0) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    const size_t lower = hull.size();
    for (size_t i = pts.size() - 1; i-- > 0;) {
        const Point2D& p = pts[i];
        while (hull.size() > lower &&
               orient(hull[hull.size() - 2], hull[hull.size() - 1], p) <= 0) {
            hull.pop_back();
        }
        hull.push_back(p);
    }
    if (hull.size() > 1) hull.pop_back();  // repeated first point
    if (hull.size() < 3) return hull;
    return hull;
}

bool point_in_polygon(Point2D p, std::span<const Point2D> polygon,
                      bool include_boundary) noexcept {
    const size_t n = polygon.size();
    if (n < 3) return false;
    for (size_t i = 0; i < n; ++i) {
        const Point2D& a = polygon[i];
        const Point2D& b = polygon[(i + 1) % n];
        if (on_segment(a, b, p)) return include_boundary;
    }
    bool inside = false;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const Point2D& a = polygon[i];
        const Point2D& b = polygon[j];
        const bool straddles = (a.y > p.y) != (b.y > p.y);
        if (straddles) {
            const double x_int = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
            if (p.x < x_int) inside = !inside;
        }
    }
    return inside;
}

bool point_in_convex_polygon(Point2D p, std::span<const Point2D> polygon,
                             bool include_boundary) noexcept {
    const size_t n = polygon.size();
    if (n < 3) return false;
    int pos = 0, neg = 0;
    bool on_edge = false;
    for (size_t i = 0; i < n; ++i) {
        const Point2D& a = polygon[i];
        const Point2D& b = polygon[(i + 1) % n];
        const int o = orient(a, b, p);
        if (o > 0) ++pos;
        else if (o < 0) ++neg;
        else if (on_segment(a, b, p)) on_edge = true;
        if (pos > 0 && neg > 0) return false;
    }
    if (on_edge) return include_boundary;
    return true;
}

static bool barycentric_inside(Point2D p, Point2D a, Point2D b, Point2D c) noexcept {
    const double d1 = cross2(sub(a, p), sub(b, p));
    const double d2 = cross2(sub(b, p), sub(c, p));
    const double d3 = cross2(sub(c, p), sub(a, p));
    const bool has_neg = (d1 < -kEps) || (d2 < -kEps) || (d3 < -kEps);
    const bool has_pos = (d1 > kEps) || (d2 > kEps) || (d3 > kEps);
    return !(has_neg && has_pos);
}

std::vector<uint8_t> alpha_shape_mask(const GridGeometry& geom,
                                      std::span<const Point2D> points,
                                      double alpha) {
    std::vector<uint8_t> mask;
    if (!geom.is_valid()) return mask;
    const auto nodes_opt = geom.checked_node_count();
    if (!nodes_opt.has_value()) return mask;
    const uint64_t nodes = *nodes_opt;
    mask.assign(static_cast<size_t>(nodes), 0);
    if (!(alpha > 0.0) || !std::isfinite(alpha) || points.size() < 3) return mask;

    // CGAL O(N log N) Delaunay triangulation instead of O(N^2) Bowyer-Watson.
    auto gmesh = gs::geom::delaunay(points);
    if (!gmesh || gmesh->triangles.empty()) return mask;

    const double dx = geom.dx();
    const double dy = geom.dy();
    const double inv_dx = dx > 0.0 ? 1.0 / dx : 0.0;
    const double inv_dy = dy > 0.0 ? 1.0 / dy : 0.0;

    for (const gs::geom::Triangle& t : gmesh->triangles) {
        if (!(t.circumradius <= alpha + 1e-12)) continue;
        const Point2D& a = gmesh->points[t.a];
        const Point2D& b = gmesh->points[t.b];
        const Point2D& c = gmesh->points[t.c];

        const double txmin = std::min({a.x, b.x, c.x});
        const double txmax = std::max({a.x, b.x, c.x});
        const double tymin = std::min({a.y, b.y, c.y});
        const double tymax = std::max({a.y, b.y, c.y});
        if (txmax < geom.xmin - kEps || txmin > geom.xmax + kEps ||
            tymax < geom.ymin - kEps || tymin > geom.ymax + kEps) {
            continue;
        }

        const uint64_t c0 = (inv_dx > 0.0 && txmin > geom.xmin)
            ? static_cast<uint64_t>(std::max<double>(0.0, std::floor((txmin - geom.xmin) * inv_dx)))
            : 0ULL;
        const uint64_t c1 = (inv_dx > 0.0)
            ? std::min<uint64_t>(geom.cols - 1,
                static_cast<uint64_t>(std::max<double>(0.0, std::ceil((txmax - geom.xmin) * inv_dx))))
            : (geom.cols - 1);
        const uint64_t r0 = (inv_dy > 0.0 && tymin > geom.ymin)
            ? static_cast<uint64_t>(std::max<double>(0.0, std::floor((tymin - geom.ymin) * inv_dy)))
            : 0ULL;
        const uint64_t r1 = (inv_dy > 0.0)
            ? std::min<uint64_t>(geom.rows - 1,
                static_cast<uint64_t>(std::max<double>(0.0, std::ceil((tymax - geom.ymin) * inv_dy))))
            : (geom.rows - 1);

        for (uint64_t r = r0; r <= r1; ++r) {
            const double y = geom.ymin + static_cast<double>(r) * dy;
            for (uint64_t col = c0; col <= c1; ++col) {
                const size_t idx = static_cast<size_t>(r * geom.cols + col);
                if (mask[idx] != 0) continue;
                const double x = geom.xmin + static_cast<double>(col) * dx;
                if (barycentric_inside(Point2D{x, y}, a, b, c)) {
                    mask[idx] = 1;
                }
            }
        }
    }
    return mask;
}

Result<std::vector<uint8_t>> build_mask(const GridGeometry& geom,
                                        std::span<const Point2D> points,
                                        const MaskConfig& cfg) {
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "grid geometry is not structurally valid");
    }
    const auto nodes_opt = geom.checked_node_count();
    if (!nodes_opt.has_value()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "grid node count overflow");
    }
    const uint64_t nodes = *nodes_opt;
    std::vector<uint8_t> mask;

    switch (cfg.mode) {
        case MaskMode::None:
            mask.assign(static_cast<size_t>(nodes), 1);
            return mask;
        case MaskMode::ConvexHull: {
            const std::vector<Point2D> hull = convex_hull(points);
            mask.assign(static_cast<size_t>(nodes), 0);
            if (hull.size() < 3) return mask;
            const double dx = geom.dx();
            const double dy = geom.dy();
            for (uint64_t r = 0; r < geom.rows; ++r) {
                const double y = geom.ymin + static_cast<double>(r) * dy;
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    if (point_in_convex_polygon(Point2D{x, y}, hull, cfg.include_boundary)) {
                        mask[static_cast<size_t>(r * geom.cols + c)] = 1;
                    }
                }
            }
            return mask;
        }
        case MaskMode::AlphaShape: {
            auto m = alpha_shape_mask(geom, points, cfg.alpha);
            if (m.size() != static_cast<size_t>(nodes)) {
                m.assign(static_cast<size_t>(nodes), 0);
            } else if (!cfg.include_boundary) {
                // Boundary of the alpha shape is the triangle edges; we only
                // support interior parity, nothing to strip here.
            }
            return m;
        }
        case MaskMode::Polygon: {
            mask.assign(static_cast<size_t>(nodes), 0);
            if (cfg.polygons.empty()) return mask;
            const double dx = geom.dx();
            const double dy = geom.dy();
            for (uint64_t r = 0; r < geom.rows; ++r) {
                const double y = geom.ymin + static_cast<double>(r) * dy;
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    const Point2D p{x, y};
                    for (const auto& poly : cfg.polygons) {
                        if (point_in_polygon(p, poly, cfg.include_boundary)) {
                            mask[static_cast<size_t>(r * geom.cols + c)] = 1;
                            break;
                        }
                    }
                }
            }
            return mask;
        }
    }
    return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                "unknown mask mode");
}

Result<void> apply_mask(Grid2D& grid, std::span<const uint8_t> mask) {
    if (!grid.has_consistent_size()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "grid z array size does not match geometry");
    }
    if (mask.size() != grid.z.size()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "mask size does not match grid node count");
    }
    for (size_t i = 0; i < grid.z.size(); ++i) {
        if (mask[i] == 0) grid.z[i] = gs::core::kNoDataValue;
    }
    grid.recompute_extents();
    return gs::core::ok_result();
}

// =============================================================================
//  PipelineCore
// =============================================================================
Result<void> PipelineCore::build(std::span<const PipelinePoint> input,
                                 const BuildOptions& opts,
                                 JobContext& job) {
    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled, "pipeline cancelled");
    }
    job.report_progress(0.0, "preprocess");
    auto stats = preprocess_points(input, opts.preprocess, points_);
    if (!stats) return stats.error();
    stats_ = *stats;

    constraints_.assign(opts.constraints.begin(), opts.constraints.end());

    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled, "pipeline cancelled");
    }
    job.report_progress(0.4, "spatial index");
    auto idx = SpatialIndex2D::build(points_);
    if (!idx) return idx.error();
    index_ = std::move(*idx);

    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled, "pipeline cancelled");
    }
    job.report_progress(0.7, "visibility graph");
    graph_ = VisibilityGraph{};
    if (opts.build_visibility) {
        auto graph = build_visibility_graph(points_, constraints_, opts.max_edge_length);
        if (!graph) return graph.error();
        graph_ = std::move(*graph);
    }
    built_ = true;
    job.report_progress(1.0, "done");
    return gs::core::ok_result();
}

Result<std::vector<NeighborHit>> PipelineCore::neighbors_of_source(
    size_t source, EllipseSectorQuery query) const {
    if (!built_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "PipelineCore::build has not been called");
    }
    if (source >= points_.size()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "source index out of range");
    }
    const Point2D src{points_[source].x, points_[source].y};
    query.center = src;

    // Filter out self and fault-blocked candidates BEFORE enforcing sector and
    // total neighbor caps so blocked samples never consume sector quota.
    return index_.query_filtered(query, [&](const NeighborHit& h) {
        if (h.index == source) return false;
        if (h.normalized_distance == 0.0 && !query.include_center) return false;
        const Point2D other{points_[h.index].x, points_[h.index].y};
        return !crossed_by_fault(src, other, constraints_);
    });
}

} // namespace gs::gridding
