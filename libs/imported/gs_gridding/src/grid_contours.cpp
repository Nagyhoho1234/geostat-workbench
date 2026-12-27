// =============================================================================
//  gs_gridding/grid_contours.cpp -- Task T-046 implementation: Grid from
//  Contours (Koshel algorithm) with fault-aware radial rays, auto-closing of
//  open contours and quadratic peak/basin extrapolation.
//
//  Spec reference: Docs/03_MATHEMATICAL_SPEC.md §3.5.
// =============================================================================

#include "grid_contours.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gs::gridding {

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

[[nodiscard]] double cross2(double ax, double ay, double bx, double by) noexcept {
    return ax * by - ay * bx;
}

[[nodiscard]] double dist2(Point2D a, Point2D b) noexcept {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    return dx * dx + dy * dy;
}

[[nodiscard]] bool finite_vertex(const Point2D& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

[[nodiscard]] bool contour_is_closed(const std::vector<Point2D>& v) noexcept {
    return v.size() >= 3 && v.front().x == v.back().x && v.front().y == v.back().y;
}

// Open polylines with at least 3 vertices are auto-closed; 2-vertex polylines
// would close into a degenerate out-and-back segment and are left open.
[[nodiscard]] bool will_auto_close(const std::vector<Point2D>& v) noexcept {
    return v.size() >= 3 && !contour_is_closed(v);
}

} // namespace

// -----------------------------------------------------------------------------
//  Validation helpers
// -----------------------------------------------------------------------------
Result<void> validate_contour_grid_config(std::span<const ContourLine> contours,
                                          const ContourGridConfig& cfg) {
    if (!std::isfinite(cfg.extrapolation_factor) || cfg.extrapolation_factor < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Contour extrapolation_factor must be finite and >= 0",
                                    "extrapolation_factor = " +
                                        std::to_string(cfg.extrapolation_factor));
    }
    if (cfg.ray_count < 4 || (cfg.ray_count % 2) != 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Contour ray_count must be even and >= 4",
                                    "ray_count = " + std::to_string(cfg.ray_count));
    }
    if (contours.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Contours requires at least one contour");
    }
    for (std::size_t i = 0; i < contours.size(); ++i) {
        const ContourLine& c = contours[i];
        if (!std::isfinite(c.z) || gs::core::is_nodata(c.z)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "Contour level Z must be finite and not NoData",
                                        "contour index = " + std::to_string(i));
        }
        if (c.vertices.size() < 2) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "Contour must have at least 2 vertices",
                                        "contour index = " + std::to_string(i));
        }
        for (const Point2D& p : c.vertices) {
            if (!finite_vertex(p)) {
                return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                            "Contour has a non-finite vertex",
                                            "contour index = " + std::to_string(i));
            }
        }
    }
    for (const ConstraintLine& f : cfg.faults) {
        for (const Point2D& p : f.vertices) {
            if (!finite_vertex(p)) {
                return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                            "Contour fault line has a non-finite vertex");
            }
        }
    }
    return gs::core::ok_result();
}

std::size_t count_auto_closed_contours(std::span<const ContourLine> contours,
                                       const ContourGridConfig& cfg) noexcept {
    if (!cfg.auto_close_open_contours) return 0;
    std::size_t n = 0;
    for (const ContourLine& c : contours) {
        if (will_auto_close(c.vertices)) ++n;
    }
    return n;
}

// -----------------------------------------------------------------------------
//  Construction
// -----------------------------------------------------------------------------
Result<ContourGridder> ContourGridder::create(std::span<const ContourLine> contours,
                                              const ContourGridConfig& cfg) {
    if (auto r = validate_contour_grid_config(contours, cfg); !r) return r.error();

    ContourGridder g;
    g.cfg_ = cfg;
    g.closed_count_ = count_auto_closed_contours(contours, cfg);

    double xmin = std::numeric_limits<double>::infinity();
    double xmax = -std::numeric_limits<double>::infinity();
    double ymin = std::numeric_limits<double>::infinity();
    double ymax = -std::numeric_limits<double>::infinity();

    for (uint64_t ci = 0; ci < contours.size(); ++ci) {
        const ContourLine& c = contours[ci];
        const std::size_t nv = c.vertices.size();
        const double z = c.z;
        for (std::size_t i = 0; i + 1 < nv; ++i) {
            const Point2D a = c.vertices[i];
            const Point2D b = c.vertices[i + 1];
            g.segments_.push_back(Segment{a, b, z, ci});
            xmin = std::min({xmin, a.x, b.x});
            xmax = std::max({xmax, a.x, b.x});
            ymin = std::min({ymin, a.y, b.y});
            ymax = std::max({ymax, a.y, b.y});
        }
        if (cfg.auto_close_open_contours && will_auto_close(c.vertices)) {
            const Point2D a = c.vertices.back();
            const Point2D b = c.vertices.front();
            if (a.x != b.x || a.y != b.y) {
                g.segments_.push_back(Segment{a, b, z, ci});
            }
        }
    }

    const double diag = std::hypot(xmax - xmin, ymax - ymin);
    g.scale_ = diag > 0.0 ? diag : 1.0;

    for (const ConstraintLine& f : cfg.faults) {
        if (!f.is_fault) continue;
        if (f.vertices.size() < 2) continue;
        std::vector<Point2D> v = f.vertices;
        if (f.closed && v.size() >= 3 &&
            (v.front().x != v.back().x || v.front().y != v.back().y)) {
            v.push_back(v.front());
        }
        g.fault_lines_.push_back(ConstraintLine{v, false, true, 0, std::nullopt});
    }

    g.ready_ = true;
    return g;
}

// -----------------------------------------------------------------------------
//  Ray / intersection machinery
// -----------------------------------------------------------------------------
double ContourGridder::nearest_fault_distance(Point2D q, double ux, double uy) const noexcept {
    double best = std::numeric_limits<double>::infinity();
    const double eps = 1e-12 * scale_;
    for (const ConstraintLine& f : fault_lines_) {
        const std::size_t nv = f.vertices.size();
        for (std::size_t i = 0; i + 1 < nv; ++i) {
            const Point2D a = f.vertices[i];
            const Point2D b = f.vertices[i + 1];
            const double dx = b.x - a.x;
            const double dy = b.y - a.y;
            const double den = cross2(ux, uy, dx, dy);
            if (std::abs(den) <= 1e-15) continue;
            const double ax = a.x - q.x;
            const double ay = a.y - q.y;
            const double t = cross2(ax, ay, dx, dy) / den;
            const double s = cross2(ax, ay, ux, uy) / den;
            if (s < -1e-12 || s > 1.0 + 1e-12) continue;
            if (t > eps && t < best) best = t;
        }
    }
    return best;
}

void ContourGridder::collect_hits(Point2D q, double ux, double uy,
                                  std::vector<Hit>& hits) const {
    hits.clear();
    const double eps = 1e-12 * scale_;
    const double fault_pos = nearest_fault_distance(q, ux, uy);

    for (const Segment& seg : segments_) {
        const double dx = seg.b.x - seg.a.x;
        const double dy = seg.b.y - seg.a.y;
        const double den = cross2(ux, uy, dx, dy);
        if (std::abs(den) <= 1e-15) continue;
        const double ax = seg.a.x - q.x;
        const double ay = seg.a.y - q.y;
        const double t = cross2(ax, ay, dx, dy) / den;
        const double s = cross2(ax, ay, ux, uy) / den;
        if (s < -1e-12 || s > 1.0 + 1e-12) continue;
        if (std::abs(t) <= eps) {
            // Query node sits on the contour: hit at distance zero.
            hits.push_back(Hit{0.0, seg.z});
            continue;
        }
        if (t > 0.0 && t < fault_pos - eps) hits.push_back(Hit{t, seg.z});
    }
    std::sort(hits.begin(), hits.end(),
              [](const Hit& a, const Hit& b) { return a.t < b.t; });
}
double ContourGridder::nearest_contour_z(Point2D q) const noexcept {
    double best_d2 = std::numeric_limits<double>::infinity();
    double best_z = gs::core::kNoDataValue;
    for (const Segment& seg : segments_) {
        const double dx = seg.b.x - seg.a.x;
        const double dy = seg.b.y - seg.a.y;
        const double len2 = dx * dx + dy * dy;
        double s = 0.0;
        if (len2 > 0.0) {
            s = std::clamp(((q.x - seg.a.x) * dx + (q.y - seg.a.y) * dy) / len2, 0.0, 1.0);
        }
        const Point2D c{seg.a.x + s * dx, seg.a.y + s * dy};
        const double d2 = dist2(q, c);
        if (d2 < best_d2) {
            best_d2 = d2;
            best_z = seg.z;
        }
    }
    return best_z;
}

// -----------------------------------------------------------------------------
//  Node evaluation
// -----------------------------------------------------------------------------
double ContourGridder::evaluate_node(Point2D q) const noexcept {
    const int lines = cfg_.ray_count / 2;
    const double factor = cfg_.extrapolation_factor;
    const double z_scale = std::max(1.0, std::abs(nearest_contour_z(q)));
    const double z_tol = 1e-9 * z_scale;
    const double eps = 1e-12 * scale_;

    std::vector<Hit> pos;
    std::vector<Hit> neg;
    pos.reserve(16);
    neg.reserve(16);

    double sum = 0.0;
    int count = 0;

    for (int k = 0; k < lines; ++k) {
        const double theta = kPi * static_cast<double>(k) / static_cast<double>(lines);
        const double theta_pos = theta;
        const double ux = std::cos(theta_pos);
        const double uy = std::sin(theta_pos);

        // Hits in the +u sense.
        collect_hits(q, ux, uy, pos);
        // Hits in the -u sense: positive distances measured along -u.
        collect_hits(q, -ux, -uy, neg);

        double line_z = 0.0;
        bool has_line = false;

        if (!pos.empty() && !neg.empty()) {
            const double d1 = pos.front().t;
            const double z1 = pos.front().z;
            const double d2 = neg.front().t;
            const double z2 = neg.front().z;

            if (std::abs(z1 - z2) > z_tol) {
                // Linear interpolation by ray distance between opposite sides.
                const double denom = d1 + d2;
                line_z = denom > 0.0 ? (z1 * d2 + z2 * d1) / denom : z1;
                has_line = true;
            } else {
                // Inside a closed contour of level z1 (same level both sides).
                if (factor <= 0.0) {
                    line_z = z1;
                    has_line = true;
                } else {
                    // Locate the nearest distinct-level crossing farther out.
                    double outer_d = std::numeric_limits<double>::infinity();
                    double outer_z = z1;
                    for (std::size_t i = 1; i < pos.size(); ++i) {
                        if (std::abs(pos[i].z - z1) > z_tol) {
                            outer_d = pos[i].t;
                            outer_z = pos[i].z;
                            break;
                        }
                    }
                    for (std::size_t i = 1; i < neg.size(); ++i) {
                        if (std::abs(neg[i].z - z1) > z_tol && neg[i].t < outer_d) {
                            outer_d = neg[i].t;
                            outer_z = neg[i].z;
                            break;
                        }
                    }
                    if (!std::isfinite(outer_d) || outer_d <= d1 + eps) {
                        // No adjacent outer contour on this line: no gradient
                        // information, so this line does not vote.
                        has_line = false;
                    } else {
                        const double d = std::min(d1, d2);
                        const double L = outer_d - d;
                        const double slope = std::abs(outer_z - z1) / L;
                        const double sign = (outer_z < z1) ? 1.0 : -1.0;
                        line_z = z1 + factor * sign * slope * (d + 0.5 * d * d / L);
                        has_line = true;
                    }
                }
            }
        } else if (!pos.empty() || !neg.empty()) {
            const std::vector<Hit>& side = !pos.empty() ? pos : neg;
            const double d1 = side.front().t;
            const double z1 = side.front().z;
            // Find the next crossing at a distinct level along the same ray.
            bool found = false;
            double d2 = 0.0;
            double z2 = z1;
            for (std::size_t i = 1; i < side.size(); ++i) {
                if (std::abs(side[i].z - z1) > z_tol) {
                    d2 = side[i].t;
                    z2 = side[i].z;
                    found = true;
                    break;
                }
            }
            if (found && d2 > d1 + eps) {
                const double m = (z2 - z1) / (d2 - d1);
                line_z = z1 - factor * m * d1;
            } else {
                line_z = z1;
            }
            has_line = true;
        }

        if (has_line) {
            sum += line_z;
            ++count;
        }
    }

    if (count == 0) {
        // No line produced a usable estimate (e.g. a single contour, or rays
        // parallel to straight contours): fall back to the nearest contour level.
        return nearest_contour_z(q);
    }
    return sum / static_cast<double>(count);
}

// -----------------------------------------------------------------------------
//  Public evaluation API
// -----------------------------------------------------------------------------
Result<double> ContourGridder::evaluate(Point2D query) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "ContourGridder is not initialised");
    }
    if (!std::isfinite(query.x) || !std::isfinite(query.y)) {
        return gs::core::kNoDataValue;
    }
    return evaluate_node(query);
}

Result<std::vector<double>>
ContourGridder::evaluate_batch(std::span<const Point2D> queries, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "ContourGridder is not initialised");
    }
    std::vector<double> out;
    out.resize(queries.size());
    for (std::size_t i = 0; i < queries.size(); ++i) {
        if (job != nullptr && (i & 255U) == 0 && job->is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "Grid from Contours cancelled");
        }
        const Point2D p = queries[i];
        out[i] = (std::isfinite(p.x) && std::isfinite(p.y)) ? evaluate_node(p)
                                                            : gs::core::kNoDataValue;
    }
    if (job != nullptr) {
        if (job->is_cancelled()) {
            return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                        "Grid from Contours cancelled");
        }
        job->report_progress(1.0, "grid_from_contours");
    }
    return out;
}

Result<Grid2D> ContourGridder::grid(const GridGeometry& geom, JobContext* job) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "ContourGridder is not initialised");
    }
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Contours: invalid grid geometry");
    }
    const auto n = geom.checked_node_count();
    if (!n.has_value()) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "Grid from Contours: node count overflows");
    }
    if (*n == 0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "Grid from Contours: empty grid geometry");
    }

    Grid2D out;
    out.geom = geom;
    out.z.resize(static_cast<std::size_t>(*n), gs::core::kNoDataValue);
    out.crs_wkt = cfg_.crs_wkt;

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        rows, cols, job, "grid_from_contours",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t row_off =
                    static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    out.z[row_off + static_cast<std::size_t>(c)] = evaluate_node(Point2D{x, y});
                }
            }
        });
    if (!run_res) return run_res.error();

    out.recompute_extents();
    return out;
}

// -----------------------------------------------------------------------------
//  Free-function facade
// -----------------------------------------------------------------------------
Result<double> contour_interpolate_point(std::span<const ContourLine> contours,
                                         Point2D query, const ContourGridConfig& cfg) {
    auto g = ContourGridder::create(contours, cfg);
    if (!g) return g.error();
    return g->evaluate(query);
}

Result<Grid2D> grid_from_contours(std::span<const ContourLine> contours,
                                  const GridGeometry& geom, const ContourGridConfig& cfg,
                                  JobContext* job) {
    auto g = ContourGridder::create(contours, cfg);
    if (!g) return g.error();
    return g->grid(geom, job);
}

Result<Grid2D> grid_from_contours(std::span<const ContourLine> contours,
                                  const GridGeometry& geom, const ContourGridConfig& cfg,
                                  JobContext& job) {
    return grid_from_contours(contours, geom, cfg, &job);
}

} // namespace gs::gridding
