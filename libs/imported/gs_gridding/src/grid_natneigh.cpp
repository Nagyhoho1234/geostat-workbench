// =============================================================================
//  gs_gridding/src/grid_natneigh.cpp -- Task T-044:
//  Natural Neighbor interpolation (Sibson Voronoi area-stealing).
// =============================================================================

#include "grid_natneigh.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <utility>
#include <vector>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>

namespace gs::gridding {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kDegToRad = 3.141592653589793238462643383279502884 / 180.0;

struct Poly {
    std::vector<Point2D> v;
};

// Clips a convex polygon by the half-plane  nx*x + ny*y <= rhs.
// Sutherland-Hodgman; returns an empty polygon when nothing remains.
Poly clip_halfplane(const Poly& in, double nx, double ny, double rhs) {
    Poly out;
    const size_t n = in.v.size();
    if (n == 0) return out;
    const double scale = std::abs(nx) + std::abs(ny) + std::abs(rhs) + 1.0;
    const double eps = 1e-14 * scale;
    out.v.reserve(n + 2);
    for (size_t i = 0; i < n; ++i) {
        const Point2D& a = in.v[i];
        const Point2D& b = in.v[(i + 1) % n];
        const double da = rhs - (nx * a.x + ny * a.y);
        const double db = rhs - (nx * b.x + ny * b.y);
        const bool ina = da >= -eps;
        const bool inb = db >= -eps;
        if (ina) out.v.push_back(a);
        if (ina != inb) {
            const double denom = da - db;
            if (std::abs(denom) > 0.0) {
                const double t = da / denom;
                out.v.push_back(Point2D{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)});
            }
        }
    }
    return out;
}

// Half-plane of points closer to `p` than to `s`:
//   2*(s.x-p.x)*x + 2*(s.y-p.y)*y <= |s|^2 - |p|^2
void clip_closer_to(const Poly& poly, Point2D p, Point2D s, Poly& out) {
    const double nx = 2.0 * (s.x - p.x);
    const double ny = 2.0 * (s.y - p.y);
    const double rhs = (s.x * s.x + s.y * s.y) - (p.x * p.x + p.y * p.y);
    out = clip_halfplane(poly, nx, ny, rhs);
}

double poly_area(const Poly& poly) noexcept {
    const size_t n = poly.v.size();
    if (n < 3) return 0.0;
    double s = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const Point2D& a = poly.v[i];
        const Point2D& b = poly.v[(i + 1) % n];
        s += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(s);
}

} // namespace

// =============================================================================
//  Config validation
// =============================================================================
Result<void> validate_natneigh_config(const NatNeighConfig& cfg) {
    if (cfg.remove_duplicates) {
        if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "duplicate_tolerance must be >= 0 and finite");
        }
    }
    if (!std::isfinite(cfg.anisotropy.ratio) || cfg.anisotropy.ratio < 1.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "anisotropy ratio must be finite and >= 1");
    }
    if (!std::isfinite(cfg.anisotropy.angle_degrees)) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "anisotropy angle_degrees must be finite");
    }
    if (!std::isfinite(cfg.hull_margin_cells) || cfg.hull_margin_cells < 0.0) {  // GW-ADAPT
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "hull_margin_cells must be finite and >= 0");
    }
    return gs::core::ok_result();
}

Point2D NaturalNeighbor::to_work(Point2D p) const noexcept {
    if (!is_anisotropic_) return p;
    const double u = ct_ * p.x + st_ * p.y;
    const double v = rho_ * (-st_ * p.x + ct_ * p.y);
    return Point2D{u, v};
}

// =============================================================================
//  NaturalNeighbor
// =============================================================================
Result<NaturalNeighbor> NaturalNeighbor::build(std::span<const PipelinePoint> samples,
                                               const NatNeighConfig& cfg,
                                               JobContext& job) {
    auto valid = validate_natneigh_config(cfg);
    if (!valid) return valid.error();

    PreprocessConfig pcfg;
    pcfg.remove_nonfinite = cfg.remove_nonfinite;
    pcfg.remove_duplicates = cfg.remove_duplicates;
    pcfg.duplicate_tolerance = cfg.duplicate_tolerance;
    pcfg.clip_to_bounds = false;
    pcfg.apply_log10 = false;
    pcfg.clamp_z = false;

    std::vector<PipelinePoint> clean;
    auto ps = preprocess_points(samples, pcfg, clean);
    if (!ps) return ps.error();
    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    "natural neighbor build cancelled");
    }
    if (clean.size() < 3) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "natural neighbor requires at least 3 valid samples",
                                    "valid=" + std::to_string(clean.size()));
    }

    NaturalNeighbor out;
    out.cfg_ = cfg;
    out.rho_ = cfg.anisotropy.ratio;
    const double theta = cfg.anisotropy.angle_degrees * kDegToRad;
    out.ct_ = std::cos(theta);
    out.st_ = std::sin(theta);
    out.is_anisotropic_ = (out.rho_ != 1.0) || (cfg.anisotropy.angle_degrees != 0.0);

    if (out.is_anisotropic_) {
        std::vector<PipelinePoint> work_pts(clean.size());
        for (size_t i = 0; i < clean.size(); ++i) {
            const Point2D wp = out.to_work(Point2D{clean[i].x, clean[i].y});
            work_pts[i] = PipelinePoint{wp.x, wp.y, clean[i].z};
        }
        auto wmesh = build_delaunay_mesh(work_pts);
        if (!wmesh) return wmesh.error();
        if (wmesh->triangles.empty()) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "samples are collinear; no triangulation exists");
        }
        out.work_mesh_ = std::move(*wmesh);
        // Mirror topology in world-space mesh_ for points() and mesh export.
        out.mesh_.points = std::move(clean);
        out.mesh_.triangles = out.work_mesh_.triangles;
        out.mesh_.adjacency = out.work_mesh_.adjacency;
    } else {
        auto mesh = build_delaunay_mesh(clean);
        if (!mesh) return mesh.error();
        if (mesh->triangles.empty()) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "samples are collinear; no triangulation exists");
        }
        out.mesh_ = std::move(*mesh);
    }

    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    "natural neighbor build cancelled");
    }

    // Precompute vertex-to-neighbor incidence list and bounding box ONCE in O(T + N)
    // so per-query Sibson evaluation avoids O(K * T) full-mesh scans.
    const DelaunayMesh& am = out.active_mesh();
    const size_t nv = am.points.size();
    out.vertex_neighbors_.assign(nv, {});
    for (const TriangTriangle& t : am.triangles) {
        out.vertex_neighbors_[t.a].push_back(t.b);
        out.vertex_neighbors_[t.a].push_back(t.c);
        out.vertex_neighbors_[t.b].push_back(t.a);
        out.vertex_neighbors_[t.b].push_back(t.c);
        out.vertex_neighbors_[t.c].push_back(t.a);
        out.vertex_neighbors_[t.c].push_back(t.b);
    }
    for (auto& vn : out.vertex_neighbors_) {
        std::sort(vn.begin(), vn.end());
        vn.erase(std::unique(vn.begin(), vn.end()), vn.end());
    }

    out.bbox_xmin_ = kInf;
    out.bbox_xmax_ = -kInf;
    out.bbox_ymin_ = kInf;
    out.bbox_ymax_ = -kInf;
    for (const PipelinePoint& p : am.points) {
        out.bbox_xmin_ = std::min(out.bbox_xmin_, p.x);
        out.bbox_xmax_ = std::max(out.bbox_xmax_, p.x);
        out.bbox_ymin_ = std::min(out.bbox_ymin_, p.y);
        out.bbox_ymax_ = std::max(out.bbox_ymax_, p.y);
    }

    out.stats_.input_count = ps->input_count;
    out.stats_.output_count = ps->output_count;
    out.stats_.dropped_nonfinite = ps->dropped_nonfinite;
    out.stats_.dropped_duplicates = ps->dropped_duplicates;
    out.stats_.triangle_count = am.triangles.size();
    out.ready_ = true;
    job.report_progress(1.0, "natneigh");
    return out;
}

Result<NaturalNeighbor> NaturalNeighbor::build(std::span<const PipelinePoint> samples,
                                               const NatNeighConfig& cfg) {
    JobContext job;
    return build(samples, cfg, job);
}

bool NaturalNeighbor::contains(double x, double y) const noexcept {
    if (!ready_) return false;
    const Point2D q = to_work(Point2D{x, y});
    const MeshLocation loc = locate_in_mesh(active_mesh(), q, -1, 1e-12);
    return loc.inside;
}

double NaturalNeighbor::evaluate(double x, double y) const noexcept {
    int hint = -1;
    return eval_impl(Point2D{x, y}, hint);
}

double NaturalNeighbor::eval_impl(Point2D q_world, int& hint) const noexcept {
    const DelaunayMesh& mesh = active_mesh();
    if (!ready_ || mesh.triangles.empty()) return gs::core::kNoDataValue;
    if (!std::isfinite(q_world.x) || !std::isfinite(q_world.y)) return gs::core::kNoDataValue;

    const Point2D q = to_work(q_world);
    const double span = std::max(1.0, std::max(std::abs(q.x), std::abs(q.y)));

    const MeshLocation loc = locate_in_mesh(mesh, q, hint, 1e-12);
    if (!loc.inside || loc.triangle < 0) return gs::core::kNoDataValue;
    hint = loc.triangle;

    const TriangTriangle& home = mesh.triangles[static_cast<size_t>(loc.triangle)];
    {
        const size_t hv[3] = {home.a, home.b, home.c};
        for (size_t k = 0; k < 3; ++k) {
            const PipelinePoint& p = mesh.points[hv[k]];
            const double d = std::hypot(q.x - p.x, q.y - p.y);
            if (d <= 1e-12 * span) return p.z;
        }
    }

    // --- Natural neighbor cavity: triangles whose circumcircle contains q ----
    // Small visited list avoids O(T) allocation per query.
    std::vector<int> visited;
    visited.reserve(32);
    auto mark_visited = [&](int ti) -> bool {
        if (std::find(visited.begin(), visited.end(), ti) != visited.end()) return false;
        visited.push_back(ti);
        return true;
    };

    std::vector<int> stack;
    stack.reserve(32);
    auto circ_contains = [&](size_t ti) noexcept -> bool {
        const TriangTriangle& t = mesh.triangles[ti];
        const PipelinePoint& a = mesh.points[t.a];
        const PipelinePoint& b = mesh.points[t.b];
        const PipelinePoint& c = mesh.points[t.c];
        const double inc = mesh_incircle(q, Point2D{a.x, a.y}, Point2D{b.x, b.y},
                                         Point2D{c.x, c.y});
        const double scale = std::abs(a.x - q.x) + std::abs(a.y - q.y)
                           + std::abs(b.x - q.x) + std::abs(b.y - q.y)
                           + std::abs(c.x - q.x) + std::abs(c.y - q.y) + 1.0;
        return inc > -1e-13 * scale * scale * scale * scale;
    };

    stack.push_back(loc.triangle);
    mark_visited(loc.triangle);
    std::vector<size_t> cavity;
    cavity.reserve(16);
    while (!stack.empty()) {
        const int ti = stack.back();
        stack.pop_back();
        if (!circ_contains(static_cast<size_t>(ti))) continue;
        cavity.push_back(static_cast<size_t>(ti));
        const auto& nb = mesh.adjacency[static_cast<size_t>(ti)];
        for (int k = 0; k < 3; ++k) {
            const int n = nb[static_cast<size_t>(k)];
            if (n >= 0 && mark_visited(n)) {
                stack.push_back(n);
            }
        }
    }
    if (cavity.empty()) cavity.push_back(static_cast<size_t>(loc.triangle));

    // Natural neighbors = unique vertices of the cavity triangles.
    std::vector<size_t> neighbors;
    neighbors.reserve(cavity.size() + 2);
    for (size_t ti : cavity) {
        const TriangTriangle& t = mesh.triangles[ti];
        const size_t vs[3] = {t.a, t.b, t.c};
        for (size_t k = 0; k < 3; ++k) {
            if (std::find(neighbors.begin(), neighbors.end(), vs[k]) == neighbors.end()) {
                neighbors.push_back(vs[k]);
            }
        }
    }

    // --- New Voronoi cell of q: intersection of closer-to-q half-planes ------
    // GW-ADAPT: bug fix ported from Gridding Studio 8f44ab1 (qa/surfer-bf):
    // the cell was clipped by a fixed box and truncated next to long hull edges.
    // Computed in q-centred coordinates. The cell is bounded for every q
    // strictly inside the hull, but next to a long hull edge it reaches about
    // L^2 / d beyond it (L = edge length, d = distance of q to the edge), so a
    // fixed clipping box truncates it and biases the weights. Start from a box
    // around the data and grow it until the cell no longer touches it (for q on
    // the hull itself the cell is unbounded; the growth is capped and the
    // weights then tend to the linear interpolation along the hull edge).
    const double ext = std::max({bbox_xmax_ - bbox_xmin_, bbox_ymax_ - bbox_ymin_, 1e-9});
    const double cx0 = 0.5 * (bbox_xmin_ + bbox_xmax_) - q.x;
    const double cy0 = 0.5 * (bbox_ymin_ + bbox_ymax_) - q.y;
    double half = 2.5 * ext + std::hypot(cx0, cy0);
    Poly new_cell;
    constexpr int kMaxGrowth = 8;  // box half-size up to ~16^8 data extents
    for (int growth = 0;; ++growth) {
        new_cell.v = {
            Point2D{cx0 - half, cy0 - half},
            Point2D{cx0 + half, cy0 - half},
            Point2D{cx0 + half, cy0 + half},
            Point2D{cx0 - half, cy0 + half},
        };
        for (size_t vi : neighbors) {
            const PipelinePoint& s = mesh.points[vi];
            Poly clipped;
            clip_closer_to(new_cell, Point2D{0.0, 0.0}, Point2D{s.x - q.x, s.y - q.y}, clipped);
            new_cell = std::move(clipped);
            if (new_cell.v.empty()) break;
        }
        if (new_cell.v.empty() || growth >= kMaxGrowth) break;
        const double on_box = 1e-9 * half;
        bool touches = false;
        for (const Point2D& v : new_cell.v) {
            if (std::abs(v.x - (cx0 - half)) <= on_box || std::abs(v.x - (cx0 + half)) <= on_box ||
                std::abs(v.y - (cy0 - half)) <= on_box || std::abs(v.y - (cy0 + half)) <= on_box) {
                touches = true;
                break;
            }
        }
        if (!touches) break;
        half *= 16.0;
    }
    const double new_area = poly_area(new_cell);
    if (!(new_area > 0.0)) {
        const double z = loc.wa * mesh.points[home.a].z
                       + loc.wb * mesh.points[home.b].z
                       + loc.wc * mesh.points[home.c].z;
        return std::isfinite(z) ? z : gs::core::kNoDataValue;
    }

    // --- Stolen areas using O(deg) precomputed vertex adjacency --------------
    double total = 0.0;
    double weighted = 0.0;
    for (size_t vi : neighbors) {
        const PipelinePoint& pi_pt = mesh.points[vi];
        const Point2D pi{pi_pt.x - q.x, pi_pt.y - q.y};  // GW-ADAPT: q-centred (8f44ab1)
        Poly cell = new_cell;
        for (size_t nj : vertex_neighbors_[vi]) {
            const PipelinePoint& pj = mesh.points[nj];
            Poly clipped;
            clip_closer_to(cell, pi, Point2D{pj.x - q.x, pj.y - q.y}, clipped);
            cell = std::move(clipped);
            if (cell.v.empty()) break;
        }
        const double a = poly_area(cell);
        if (a > 0.0) {
            total += a;
            weighted += a * pi_pt.z;
        }
    }
    if (!(total > 0.0)) {
        const double z = loc.wa * mesh.points[home.a].z
                       + loc.wb * mesh.points[home.b].z
                       + loc.wc * mesh.points[home.c].z;
        return std::isfinite(z) ? z : gs::core::kNoDataValue;
    }
    const double z = weighted / total;
    return std::isfinite(z) ? z : gs::core::kNoDataValue;
}

Result<void> NaturalNeighbor::evaluate(std::span<const Point2D> query,
                                       std::span<double> out,
                                       JobContext& job) const {
    if (out.size() != query.size()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "evaluate: query and out spans must have the same size");
    }
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "evaluate: interpolator has not been built");
    }
    int hint = -1;
    const double n = static_cast<double>(query.size() > 0 ? query.size() : 1);
    for (size_t i = 0; i < query.size(); ++i) {
        if ((i & 0xFFu) == 0u) {
            if (job.is_cancelled()) {
                return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                            "natural neighbor evaluation cancelled");
            }
            job.report_progress(static_cast<double>(i) / n, "natneigh");
        }
        out[i] = eval_impl(query[i], hint);
    }
    job.report_progress(1.0, "natneigh");
    return gs::core::ok_result();
}

Result<Grid2D> NaturalNeighbor::grid(const GridGeometry& geom, JobContext& job) const {
    if (!geom.is_valid()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "grid: invalid GridGeometry");
    }
    const auto nodes = geom.checked_node_count();
    if (!nodes) {
        return gs::core::make_error(gs::core::ErrorCode::OutOfMemory,
                                    "grid: node count overflow");
    }
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "grid: interpolator has not been built");
    }

    Grid2D out;
    out.geom = geom;
    out.z.assign(static_cast<size_t>(*nodes), gs::core::kNoDataValue);

    auto run_res = detail::parallel_for_row_chunks(
        geom.rows, geom.cols, &job, "natneigh",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            int hint = -1;
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.y_at(r);
                const size_t row_off =
                    static_cast<size_t>(r) * static_cast<size_t>(geom.cols);
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    const double x = geom.x_at(c);
                    out.z[row_off + static_cast<size_t>(c)] = eval_impl(Point2D{x, y}, hint);
                }
            }
        });
    if (!run_res) return run_res.error();
    // GW-ADAPT: Surfer-compatible hull margin (NatNeighConfig::hull_margin_cells).
    if (cfg_.hull_margin_cells > 0.0 && geom.cols > 1 && geom.rows > 1) {
        // hull boundary = mesh edges without a neighbour (world coordinates)
        struct Seg { double ax, ay, bx, by; };
        std::vector<Seg> hull;
        for (size_t t = 0; t < mesh_.triangles.size(); ++t) {
            const TriangTriangle& tr = mesh_.triangles[t];
            const size_t v[3] = {tr.a, tr.b, tr.c};
            for (int e = 0; e < 3; ++e) {
                if (mesh_.adjacency[t][static_cast<size_t>(e)] >= 0) continue;
                const PipelinePoint& p = mesh_.points[v[(e + 1) % 3]];
                const PipelinePoint& q = mesh_.points[v[(e + 2) % 3]];
                hull.push_back({p.x, p.y, q.x, q.y});
            }
        }
        const double margin = cfg_.hull_margin_cells * std::min(geom.dx(), geom.dy());
        const double m2 = margin * margin;
        for (uint64_t r = 0; r < geom.rows; ++r) {
            for (uint64_t c = 0; c < geom.cols; ++c) {
                double& z = out.z[static_cast<size_t>(r) * static_cast<size_t>(geom.cols) +
                                  static_cast<size_t>(c)];
                if (gs::core::is_nodata(z)) continue;
                const double px = geom.x_at(c), py = geom.y_at(r);
                for (const Seg& sg : hull) {
                    const double ex = sg.bx - sg.ax, ey = sg.by - sg.ay;
                    const double l2 = ex * ex + ey * ey;
                    double t = l2 > 0.0 ? ((px - sg.ax) * ex + (py - sg.ay) * ey) / l2 : 0.0;
                    t = std::clamp(t, 0.0, 1.0);
                    const double qx = sg.ax + t * ex - px, qy = sg.ay + t * ey - py;
                    if (qx * qx + qy * qy < m2) {
                        z = gs::core::kNoDataValue;
                        break;
                    }
                }
            }
        }
    }
    out.recompute_extents();
    return out;
}

// -----------------------------------------------------------------------------
//  Mesh export helpers (delegate to the shared linear triangulation codec)
// -----------------------------------------------------------------------------
Result<std::string> NaturalNeighbor::to_bln(const MeshExportOptions& opts) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "to_bln: interpolator has not been built");
    }
    // Reuse the canonical triangle-mesh .BLN formatting directly.
    std::string text;
    text.reserve(mesh_.triangles.size() * 96);
    auto fmt = [](double v) -> std::string {
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), v);
        if (res.ec == std::errc{}) return std::string(buf, res.ptr);
        return std::to_string(v);
    };
    for (const TriangTriangle& t : mesh_.triangles) {
        const size_t idx[4] = {t.a, t.b, t.c, t.a};
        text += "4,";
        text += std::to_string(opts.blank_flag);
        text += "\n";
        for (int k = 0; k < 4; ++k) {
            const PipelinePoint& p = mesh_.points[idx[k]];
            text += fmt(p.x);
            text += ",";
            text += fmt(p.y);
            if (opts.include_z) {
                text += ",";
                text += fmt(p.z);
            }
            text += "\n";
        }
    }
    return text;
}

Result<void> NaturalNeighbor::export_bln(const std::filesystem::path& path,
                                         const MeshExportOptions& opts) const {
    auto text = to_bln(opts);
    if (!text) return text.error();
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::FILE* f = std::fopen(path.string().c_str(), "wb");
    if (!f) {
        return gs::core::make_error(gs::core::ErrorCode::FileNotFound,
                                    "export_bln: cannot open file for writing",
                                    path.string());
    }
    const size_t written = std::fwrite(text->data(), 1, text->size(), f);
    std::fclose(f);
    if (written != text->size()) {
        return gs::core::make_error(gs::core::ErrorCode::FileNotFound,
                                    "export_bln: short write", path.string());
    }
    return gs::core::ok_result();
}

Result<void> NaturalNeighbor::export_shp(const std::filesystem::path& path) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "export_shp: interpolator has not been built");
    }
    // Reuse the shared shapefile writer.
    return detail_export_mesh_shp(mesh_, path);
}

// =============================================================================
//  One-shot facade
// =============================================================================
Result<Grid2D> grid_natural_neighbor(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom,
                                     const NatNeighConfig& cfg,
                                     JobContext& job) {
    auto model = NaturalNeighbor::build(samples, cfg, job);
    if (!model) return model.error();
    return model->grid(geom, job);
}

} // namespace gs::gridding
