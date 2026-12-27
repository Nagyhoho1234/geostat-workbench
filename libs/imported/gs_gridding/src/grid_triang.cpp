// =============================================================================
//  gs_gridding/src/grid_triang.cpp -- Task T-044:
//  Triangulation with Linear Interpolation (Delaunay + barycentric weights).
// =============================================================================

#include "grid_triang.hpp"

#include "../../gs_geom/src/triangulation.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>
#include <array>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <system_error>

namespace gs::gridding {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// -----------------------------------------------------------------------------
//  Scalar helpers
// -----------------------------------------------------------------------------
inline double cross_ld(long double ax, long double ay,
                       long double bx, long double by) noexcept {
    return static_cast<double>(ax * by - ay * bx);
}

// Locale-independent shortest round-trip formatting.
std::string fmt_double(double v) {
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec == std::errc{}) {
        return std::string(buf, res.ptr);
    }
    return std::to_string(v);
}

inline bool point_is_finite(const PipelinePoint& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

// -----------------------------------------------------------------------------
//  Binary writers for the ESRI Shapefile codec
// -----------------------------------------------------------------------------
void put_le32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void put_le64(std::vector<uint8_t>& out, double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof(bits));
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<uint8_t>((bits >> (8 * i)) & 0xFF));
    }
}

void put_le16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

// Writes the 32-byte dBASE field descriptor (name padded to 11 bytes).
void put_dbf_field(std::vector<uint8_t>& out, const char* name, char type,
                   uint8_t width, uint8_t decimals) {
    size_t n = std::strlen(name);
    if (n > 10) n = 10;
    for (size_t i = 0; i < 11; ++i) {
        out.push_back(i < n ? static_cast<uint8_t>(name[i]) : uint8_t{0});
    }
    out.push_back(static_cast<uint8_t>(type));
    out.push_back(static_cast<uint8_t>(4));   // reserved / field data address
    out.push_back(static_cast<uint8_t>(0));
    out.push_back(static_cast<uint8_t>(0));
    out.push_back(static_cast<uint8_t>(0));
    out.push_back(width);
    out.push_back(decimals);
    for (int i = 0; i < 14; ++i) out.push_back(0);  // reserved
}

std::string dbf_number(double v, uint8_t width, uint8_t decimals) {
    std::string s;
    if (!std::isfinite(v)) {
        s.clear();
    } else {
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), v,
                                       std::chars_format::fixed, decimals);
        if (res.ec == std::errc{}) s.assign(buf, res.ptr);
    }
    if (s.size() > width) {
        // Degrade precision if the fixed representation is too wide.
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), v,
                                       std::chars_format::fixed, 0);
        if (res.ec == std::errc{}) s.assign(buf, res.ptr);
        if (s.size() > width) s.resize(width);
    }
    if (s.size() < width) s.insert(s.begin(), width - s.size(), ' ');
    return s;
}

// Cheap point-in-convex-hull using the mesh's own boundary edges (no need for
// a separate hull raster): a point is inside iff every hull edge keeps it on
// the left (CCW) side. For performance we instead rely on locate_in_mesh,
// which already returns inside == false outside the mesh.

} // namespace

// =============================================================================
//  Predicates
// =============================================================================
double mesh_orient2d(Point2D a, Point2D b, Point2D c) noexcept {
    const long double abx = static_cast<long double>(b.x) - a.x;
    const long double aby = static_cast<long double>(b.y) - a.y;
    const long double acx = static_cast<long double>(c.x) - a.x;
    const long double acy = static_cast<long double>(c.y) - a.y;
    return cross_ld(abx, aby, acx, acy);
}

double mesh_incircle(Point2D p, Point2D a, Point2D b, Point2D c) noexcept {
    const long double ax = static_cast<long double>(a.x) - p.x;
    const long double ay = static_cast<long double>(a.y) - p.y;
    const long double bx = static_cast<long double>(b.x) - p.x;
    const long double by = static_cast<long double>(b.y) - p.y;
    const long double cx = static_cast<long double>(c.x) - p.x;
    const long double cy = static_cast<long double>(c.y) - p.y;
    const long double a2 = ax * ax + ay * ay;
    const long double b2 = bx * bx + by * by;
    const long double c2 = cx * cx + cy * cy;
    const long double det = a2 * (bx * cy - by * cx)
                          - b2 * (ax * cy - ay * cx)
                          + c2 * (ax * by - ay * bx);
    return static_cast<double>(det);
}

Point2D mesh_circumcenter(Point2D a, Point2D b, Point2D c) noexcept {
    const long double abx = static_cast<long double>(b.x) - a.x;
    const long double aby = static_cast<long double>(b.y) - a.y;
    const long double acx = static_cast<long double>(c.x) - a.x;
    const long double acy = static_cast<long double>(c.y) - a.y;
    const long double d = 2.0L * (abx * acy - aby * acx);
    if (std::abs(d) <= 1e-300L) return Point2D{kInf, kInf};
    const long double a2 = abx * abx + aby * aby;
    const long double b2 = acx * acx + acy * acy;
    const long double ux = (a2 * acy - b2 * aby) / d;
    const long double uy = (abx * b2 - acx * a2) / d;
    return Point2D{static_cast<double>(static_cast<long double>(a.x) + ux),
                   static_cast<double>(static_cast<long double>(a.y) + uy)};
}

// =============================================================================
//  Delaunay & Constrained Delaunay triangulation (CGAL-backed via gs_geom)
// =============================================================================
namespace {

void finalize_mesh_triangles_and_adjacency(DelaunayMesh& mesh) {
    // Ensure CCW orientation and canonical deterministic triangle order.
    for (TriangTriangle& tri : mesh.triangles) {
        const PipelinePoint& qa = mesh.points[tri.a];
        const PipelinePoint& qb = mesh.points[tri.b];
        const PipelinePoint& qc = mesh.points[tri.c];
        if (mesh_orient2d(Point2D{qa.x, qa.y}, Point2D{qb.x, qb.y}, Point2D{qc.x, qc.y}) < 0.0) {
            std::swap(tri.b, tri.c);
        }
    }
    std::sort(mesh.triangles.begin(), mesh.triangles.end(),
              [](const TriangTriangle& l, const TriangTriangle& r) {
                  if (l.a != r.a) return l.a < r.a;
                  if (l.b != r.b) return l.b < r.b;
                  return l.c < r.c;
              });

    mesh.adjacency.assign(mesh.triangles.size(), std::array<int, 3>{-1, -1, -1});
    struct EdgeKey {
        size_t lo, hi;
        bool operator==(const EdgeKey& o) const noexcept { return lo == o.lo && hi == o.hi; }
    };
    struct EdgeHash {
        size_t operator()(const EdgeKey& k) const noexcept {
            return std::hash<size_t>{}(k.lo) * 0x9E3779B97F4A7C15ULL
                 ^ (std::hash<size_t>{}(k.hi) + 0x9E3779B97F4A7C15ULL + (k.lo << 6) + (k.lo >> 2));
        }
    };
    struct EdgeOwner {
        int tri{-1};
        int slot{-1};
    };
    std::unordered_map<EdgeKey, EdgeOwner, EdgeHash> seen;
    seen.reserve(mesh.triangles.size() * 3);
    for (size_t ti = 0; ti < mesh.triangles.size(); ++ti) {
        const TriangTriangle& t = mesh.triangles[ti];
        const size_t v[3] = {t.a, t.b, t.c};
        for (int k = 0; k < 3; ++k) {
            const size_t u0 = v[(k + 1) % 3];
            const size_t u1 = v[(k + 2) % 3];
            const EdgeKey key{std::min(u0, u1), std::max(u0, u1)};
            auto it = seen.find(key);
            if (it == seen.end()) {
                seen.emplace(key, EdgeOwner{static_cast<int>(ti), k});
            } else {
                mesh.adjacency[ti][static_cast<size_t>(k)] = it->second.tri;
                mesh.adjacency[static_cast<size_t>(it->second.tri)]
                              [static_cast<size_t>(it->second.slot)] = static_cast<int>(ti);
            }
        }
    }
}

void current_dbf_yymmdd(uint8_t& yy, uint8_t& mm, uint8_t& dd) noexcept {
    const std::time_t now = std::time(nullptr);
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &now);
#else
    gmtime_r(&now, &tm_utc);
#endif
    const int yr = std::clamp(tm_utc.tm_year, 0, 255);
    yy = static_cast<uint8_t>(yr);
    mm = static_cast<uint8_t>(std::clamp(tm_utc.tm_mon + 1, 1, 12));
    dd = static_cast<uint8_t>(std::clamp(tm_utc.tm_mday, 1, 31));
}

} // namespace

Result<DelaunayMesh> build_delaunay_mesh(std::span<const PipelinePoint> points) {
    DelaunayMesh mesh;
    mesh.points.assign(points.begin(), points.end());
    if (mesh.points.size() < 3) return mesh;

    for (const PipelinePoint& p : mesh.points) {
        if (!point_is_finite(p)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "delaunay mesh received a non-finite point");
        }
    }

    std::vector<Point2D> pts2d;
    pts2d.reserve(mesh.points.size());
    for (const PipelinePoint& p : mesh.points) pts2d.push_back(Point2D{p.x, p.y});

    auto gmesh = gs::geom::delaunay(pts2d);
    if (!gmesh) {
        // Fewer than 3 distinct points yields an empty triangulation without error.
        if (gmesh.error().code == gs::core::ErrorCode::InvalidArgument) {
            return mesh;
        }
        return gmesh.error();
    }

    mesh.triangles.reserve(gmesh->triangles.size());
    for (const gs::geom::Triangle& gt : gmesh->triangles) {
        const size_t ia = gmesh->source_index[gt.a];
        const size_t ib = gmesh->source_index[gt.b];
        const size_t ic = gmesh->source_index[gt.c];
        if (ia >= mesh.points.size() || ib >= mesh.points.size() || ic >= mesh.points.size()) {
            continue;
        }
        mesh.triangles.push_back(TriangTriangle{ia, ib, ic});
    }
    finalize_mesh_triangles_and_adjacency(mesh);
    return mesh;
}

Result<DelaunayMesh> build_constrained_delaunay_mesh(
    std::span<const PipelinePoint> points,
    std::span<const ConstraintLine> constraints) {
    if (constraints.empty()) {
        return build_delaunay_mesh(points);
    }

    DelaunayMesh mesh;
    mesh.points.assign(points.begin(), points.end());
    if (mesh.points.size() < 3) return mesh;

    for (const PipelinePoint& p : mesh.points) {
        if (!point_is_finite(p)) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "constrained delaunay mesh received a non-finite point");
        }
    }

    std::vector<Point2D> all_pts;
    all_pts.reserve(mesh.points.size() + constraints.size() * 4);
    for (const PipelinePoint& p : mesh.points) {
        all_pts.push_back(Point2D{p.x, p.y});
    }

    // Track explicit Z values carried by breakline constraint vertices.
    std::vector<std::optional<double>> vertex_z(mesh.points.size());
    for (size_t i = 0; i < mesh.points.size(); ++i) vertex_z[i] = mesh.points[i].z;

    std::vector<gs::geom::ConstraintEdge> edges;
    for (const ConstraintLine& line : constraints) {
        for (const Point2D& v : line.vertices) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
                return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                            "constraint line has a non-finite vertex");
            }
        }
        if (line.vertices.size() < 2) continue;
        const size_t base = all_pts.size();
        const std::optional<double> line_z =
            (!line.is_fault && line.z.has_value() && std::isfinite(*line.z))
                ? line.z
                : std::nullopt;
        for (const Point2D& v : line.vertices) {
            all_pts.push_back(v);
            vertex_z.push_back(line_z);
        }
        for (size_t k = 0; k + 1 < line.vertices.size(); ++k) {
            edges.push_back(gs::geom::ConstraintEdge{base + k, base + k + 1});
        }
        if (line.closed && line.vertices.size() >= 3) {
            edges.push_back(gs::geom::ConstraintEdge{base + line.vertices.size() - 1, base});
        }
    }

    if (edges.empty()) {
        return build_delaunay_mesh(points);
    }

    auto gmesh = gs::geom::triangulate_constrained(all_pts, edges);
    if (!gmesh) {
        if (gmesh.error().code == gs::core::ErrorCode::InvalidArgument) {
            return mesh;
        }
        return gmesh.error();
    }

    // Build a KD-tree of original samples to assign finite Z to fault / Steiner
    // vertices that have no explicit Z.
    auto sample_idx = SpatialIndex2D::build(mesh.points);

    // Map CGAL vertex ids into mesh.points (original samples keep indices 0..n-1).
    std::vector<size_t> cgal_to_mesh(gmesh->points.size(), 0);
    for (size_t vi = 0; vi < gmesh->points.size(); ++vi) {
        const size_t src = gmesh->source_index[vi];
        if (src < points.size()) {
            cgal_to_mesh[vi] = src;
        } else {
            const Point2D pt = gmesh->points[vi];
            double zval = 0.0;
            if (src < vertex_z.size() && vertex_z[src].has_value()) {
                zval = *vertex_z[src];
            } else if (sample_idx) {
                auto nn = sample_idx->query_knn_aniso(pt, 1, 0.0, 1.0, 0.0);
                if (!nn.empty()) zval = mesh.points[nn.front().second].z;
            }
            cgal_to_mesh[vi] = mesh.points.size();
            mesh.points.push_back(PipelinePoint{pt.x, pt.y, zval});
        }
    }

    mesh.triangles.reserve(gmesh->triangles.size());
    for (const gs::geom::Triangle& gt : gmesh->triangles) {
        const size_t ia = cgal_to_mesh[gt.a];
        const size_t ib = cgal_to_mesh[gt.b];
        const size_t ic = cgal_to_mesh[gt.c];
        if (ia == ib || ib == ic || ic == ia) continue;
        mesh.triangles.push_back(TriangTriangle{ia, ib, ic});
    }
    finalize_mesh_triangles_and_adjacency(mesh);
    return mesh;
}

// =============================================================================
//  Point location
// =============================================================================
MeshLocation locate_in_mesh(const DelaunayMesh& mesh, Point2D q,
                            int hint, double eps) noexcept {
    MeshLocation loc;
    const size_t nt = mesh.triangles.size();
    if (nt == 0) return loc;
    if (!std::isfinite(q.x) || !std::isfinite(q.y)) return loc;

    auto bary = [&](size_t ti, double& wa, double& wb, double& wc) noexcept -> bool {
        const TriangTriangle& t = mesh.triangles[ti];
        const PipelinePoint& a = mesh.points[t.a];
        const PipelinePoint& b = mesh.points[t.b];
        const PipelinePoint& c = mesh.points[t.c];
        const double denom = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
        const double scale = std::abs(a.x) + std::abs(a.y) + std::abs(b.x) + std::abs(b.y)
                           + std::abs(c.x) + std::abs(c.y) + 1.0;
        if (std::abs(denom) <= 1e-15 * scale * scale) return false;
        wa = ((b.y - c.y) * (q.x - c.x) + (c.x - b.x) * (q.y - c.y)) / denom;
        wb = ((c.y - a.y) * (q.x - c.x) + (a.x - c.x) * (q.y - c.y)) / denom;
        wc = 1.0 - wa - wb;
        return true;
    };

    auto consider = [&](size_t ti) noexcept -> bool {
        double wa = 0.0, wb = 0.0, wc = 0.0;
        if (!bary(ti, wa, wb, wc)) return false;
        if (wa >= -eps && wb >= -eps && wc >= -eps) {
            // Clamp tiny negatives from boundary rounding into [0, 1].
            wa = std::max(0.0, wa);
            wb = std::max(0.0, wb);
            wc = std::max(0.0, wc);
            const double s = wa + wb + wc;
            if (s > 0.0) {
                wa /= s;
                wb /= s;
                wc /= s;
            }
            loc.triangle = static_cast<int>(ti);
            loc.wa = wa;
            loc.wb = wb;
            loc.wc = wc;
            loc.inside = true;
            return true;
        }
        return false;
    };

    // March across adjacency from the hint triangle.
    int cur = (hint >= 0 && static_cast<size_t>(hint) < nt) ? hint : 0;
    const size_t max_steps = nt * 4 + 16;
    for (size_t step = 0; step < max_steps; ++step) {
        if (consider(static_cast<size_t>(cur))) return loc;
        double wa = 0.0, wb = 0.0, wc = 0.0;
        if (!bary(static_cast<size_t>(cur), wa, wb, wc)) break;
        int slot = 0;
        double worst = wa;
        if (wb < worst) { worst = wb; slot = 1; }
        if (wc < worst) { worst = wc; slot = 2; }
        const int nxt = mesh.adjacency[static_cast<size_t>(cur)][static_cast<size_t>(slot)];
        if (nxt < 0) break;   // walked out through the hull -> outside
        cur = nxt;
    }

    // Fallback: exhaustive scan (guarantees correctness even after a bad hint).
    for (size_t ti = 0; ti < nt; ++ti) {
        if (static_cast<int>(ti) == cur) continue;
        if (consider(ti)) return loc;
    }
    return loc;
}

// =============================================================================
//  Config validation
// =============================================================================
Result<void> validate_triang_config(const TriangConfig& cfg) {
    if (cfg.remove_duplicates) {
        if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
            return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                        "duplicate_tolerance must be >= 0 and finite");
        }
    }
    if (!std::isfinite(cfg.breakline_tolerance) || cfg.breakline_tolerance < 0.0) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "breakline_tolerance must be >= 0 and finite");
    }
    for (const ConstraintLine& line : cfg.constraints) {
        for (const Point2D& v : line.vertices) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
                return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                            "constraint line has a non-finite vertex");
            }
        }
    }
    return gs::core::ok_result();
}

// =============================================================================
//  LinearTriangulation
// =============================================================================
Result<LinearTriangulation> LinearTriangulation::build(std::span<const PipelinePoint> samples,
                                                       const TriangConfig& cfg,
                                                       JobContext& job) {
    auto valid = validate_triang_config(cfg);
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
                                    "triangulation build cancelled");
    }
    if (clean.size() < 3) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "triangulation requires at least 3 valid samples",
                                    "valid=" + std::to_string(clean.size()));
    }

    if (cfg.apply_breakline_supersede && !cfg.constraints.empty()) {
        (void)supersede_points_by_breaklines(std::span<PipelinePoint>(clean),
                                             cfg.constraints, cfg.breakline_tolerance);
    }

    auto mesh = cfg.constraints.empty()
                    ? build_delaunay_mesh(clean)
                    : build_constrained_delaunay_mesh(clean, cfg.constraints);
    if (!mesh) return mesh.error();
    if (mesh->triangles.empty()) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "samples are collinear; no triangulation exists");
    }
    if (job.is_cancelled()) {
        return gs::core::make_error(gs::core::ErrorCode::Cancelled,
                                    "triangulation build cancelled");
    }

    LinearTriangulation out;
    out.cfg_ = cfg;
    out.stats_.input_count = ps->input_count;
    out.stats_.output_count = ps->output_count;
    out.stats_.dropped_nonfinite = ps->dropped_nonfinite;
    out.stats_.dropped_duplicates = ps->dropped_duplicates;
    out.stats_.triangle_count = mesh->triangles.size();
    out.mesh_ = std::move(*mesh);
    out.ready_ = true;
    job.report_progress(1.0, "triang");
    return out;
}

Result<LinearTriangulation> LinearTriangulation::build(std::span<const PipelinePoint> samples,
                                                       const TriangConfig& cfg) {
    JobContext job;
    return build(samples, cfg, job);
}

bool LinearTriangulation::contains(double x, double y) const noexcept {
    if (!ready_) return false;
    const MeshLocation loc = locate_in_mesh(mesh_, Point2D{x, y}, -1, 1e-12);
    return loc.inside;
}

double LinearTriangulation::evaluate(double x, double y) const noexcept {
    int hint = -1;
    return eval_impl(Point2D{x, y}, hint);
}

double LinearTriangulation::eval_impl(Point2D q, int& hint) const noexcept {
    if (!ready_ || mesh_.triangles.empty()) return gs::core::kNoDataValue;
    if (!std::isfinite(q.x) || !std::isfinite(q.y)) return gs::core::kNoDataValue;
    const MeshLocation loc = locate_in_mesh(mesh_, q, hint, 1e-12);
    if (!loc.inside || loc.triangle < 0) return gs::core::kNoDataValue;
    hint = loc.triangle;
    const TriangTriangle& t = mesh_.triangles[static_cast<size_t>(loc.triangle)];
    const double z = loc.wa * mesh_.points[t.a].z
                   + loc.wb * mesh_.points[t.b].z
                   + loc.wc * mesh_.points[t.c].z;
    if (!std::isfinite(z)) return gs::core::kNoDataValue;
    return z;
}

Result<void> LinearTriangulation::evaluate(std::span<const Point2D> query,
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
                                            "triangulation evaluation cancelled");
            }
            job.report_progress(static_cast<double>(i) / n, "triang");
        }
        out[i] = eval_impl(query[i], hint);
    }
    job.report_progress(1.0, "triang");
    return gs::core::ok_result();
}

Result<Grid2D> LinearTriangulation::grid(const GridGeometry& geom, JobContext& job) const {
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
    out.crs_wkt = {};

    auto run_res = detail::parallel_for_row_chunks(
        geom.rows, geom.cols, &job, "triang",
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
    out.recompute_extents();
    return out;
}

// =============================================================================
//  Mesh export: .BLN
// =============================================================================
Result<std::string> LinearTriangulation::to_bln(const MeshExportOptions& opts) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "to_bln: interpolator has not been built");
    }
    std::string text;
    text.reserve(mesh_.triangles.size() * 96);
    for (const TriangTriangle& t : mesh_.triangles) {
        const size_t idx[4] = {t.a, t.b, t.c, t.a};   // closed polygon ring
        text += "4,";
        text += std::to_string(opts.blank_flag);
        text += "\n";
        for (int k = 0; k < 4; ++k) {
            const PipelinePoint& p = mesh_.points[idx[k]];
            text += fmt_double(p.x);
            text += ",";
            text += fmt_double(p.y);
            if (opts.include_z) {
                text += ",";
                text += fmt_double(p.z);
            }
            text += "\n";
        }
    }
    return text;
}

Result<void> LinearTriangulation::export_bln(const std::filesystem::path& path,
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
                                    "export_bln: short write",
                                    path.string());
    }
    return gs::core::ok_result();
}

// =============================================================================
//  Mesh export: ESRI Shapefile (shape type 5 = Polygon, 2D)
// =============================================================================
Result<void> LinearTriangulation::export_shp(const std::filesystem::path& path) const {
    if (!ready_) {
        return gs::core::make_error(gs::core::ErrorCode::InvalidArgument,
                                    "export_shp: interpolator has not been built");
    }
    return detail_export_mesh_shp(mesh_, path);
}

Result<void> detail_export_mesh_shp(const DelaunayMesh& mesh_in,
                                    const std::filesystem::path& path) {
    const DelaunayMesh& mesh = mesh_in;
    const size_t nt = mesh.triangles.size();

    // --- Build .shp and .shx bodies -----------------------------------------
    std::vector<uint8_t> shp;
    std::vector<uint8_t> shx;
    shp.reserve(100 + nt * 128);
    shx.reserve(100 + nt * 8);
    shp.resize(100, 0);
    shx.resize(100, 0);

    double xmin = kInf, ymin = kInf, xmax = -kInf, ymax = -kInf;
    for (const TriangTriangle& t : mesh.triangles) {
        const PipelinePoint* v[3] = {&mesh.points[t.a], &mesh.points[t.b],
                                     &mesh.points[t.c]};
        for (int k = 0; k < 3; ++k) {
            xmin = std::min(xmin, v[k]->x);
            xmax = std::max(xmax, v[k]->x);
            ymin = std::min(ymin, v[k]->y);
            ymax = std::max(ymax, v[k]->y);
        }
        std::vector<uint8_t> content;
        content.reserve(4 + 32 + 4 + 4 + 4 + 4 * 16);
        put_le32(content, 5);                     // shape type Polygon
        put_le64(content, xmin);                  // placeholder, fixed below per record
        put_le64(content, ymin);
        put_le64(content, xmax);
        put_le64(content, ymax);
        const uint32_t num_parts = 1;
        const uint32_t num_points = 4;            // ring closed (a,b,c,a)
        put_le32(content, num_parts);
        put_le32(content, num_points);
        put_le32(content, 0);                     // parts[0] = 0
        // ESRI Shapefile spec: outer polygon rings must be wound clockwise (CW).
        // Triangles in DelaunayMesh are CCW (a, b, c), so (a, c, b, a) is CW.
        const size_t ring[4] = {t.a, t.c, t.b, t.a};
        for (int k = 0; k < 4; ++k) {
            put_le64(content, mesh.points[ring[k]].x);
            put_le64(content, mesh.points[ring[k]].y);
        }
        // Fix per-record bbox from this triangle's vertices.
        const double rx0 = std::min({v[0]->x, v[1]->x, v[2]->x});
        const double rx1 = std::max({v[0]->x, v[1]->x, v[2]->x});
        const double ry0 = std::min({v[0]->y, v[1]->y, v[2]->y});
        const double ry1 = std::max({v[0]->y, v[1]->y, v[2]->y});
        auto write_le64_at = [&](size_t off, double d) {
            uint64_t bits = 0;
            std::memcpy(&bits, &d, sizeof(bits));
            for (int b = 0; b < 8; ++b) {
                content[off + static_cast<size_t>(b)] = static_cast<uint8_t>((bits >> (8 * b)) & 0xFF);
            }
        };
        write_le64_at(4, rx0);
        write_le64_at(12, ry0);
        write_le64_at(20, rx1);
        write_le64_at(28, ry1);

        const uint32_t rec_no = static_cast<uint32_t>(shx.size() / 8 - 11);  // 1-based
        // shx entry: offset (16-bit words) and content length (16-bit words)
        const uint32_t offset_words = static_cast<uint32_t>(shp.size() / 2);
        const uint32_t content_words = static_cast<uint32_t>(content.size() / 2);
        shx.push_back(static_cast<uint8_t>((offset_words >> 24) & 0xFF));
        shx.push_back(static_cast<uint8_t>((offset_words >> 16) & 0xFF));
        shx.push_back(static_cast<uint8_t>((offset_words >> 8) & 0xFF));
        shx.push_back(static_cast<uint8_t>(offset_words & 0xFF));
        shx.push_back(static_cast<uint8_t>((content_words >> 24) & 0xFF));
        shx.push_back(static_cast<uint8_t>((content_words >> 16) & 0xFF));
        shx.push_back(static_cast<uint8_t>((content_words >> 8) & 0xFF));
        shx.push_back(static_cast<uint8_t>(content_words & 0xFF));

        // .shp record header
        shp.push_back(static_cast<uint8_t>((rec_no >> 24) & 0xFF));
        shp.push_back(static_cast<uint8_t>((rec_no >> 16) & 0xFF));
        shp.push_back(static_cast<uint8_t>((rec_no >> 8) & 0xFF));
        shp.push_back(static_cast<uint8_t>(rec_no & 0xFF));
        shp.push_back(static_cast<uint8_t>((content_words >> 24) & 0xFF));
        shp.push_back(static_cast<uint8_t>((content_words >> 16) & 0xFF));
        shp.push_back(static_cast<uint8_t>((content_words >> 8) & 0xFF));
        shp.push_back(static_cast<uint8_t>(content_words & 0xFF));
        shp.insert(shp.end(), content.begin(), content.end());
    }
    // --- Header fields -------------------------------------------------------
    auto write_shp_header = [&](std::vector<uint8_t>& buf) {
        const uint32_t file_words = static_cast<uint32_t>(buf.size() / 2);
        // file code 9994 (big endian)
        buf[0] = 0; buf[1] = 0; buf[2] = 0x27; buf[3] = 0x0A;
        buf[24] = static_cast<uint8_t>((file_words >> 24) & 0xFF);
        buf[25] = static_cast<uint8_t>((file_words >> 16) & 0xFF);
        buf[26] = static_cast<uint8_t>((file_words >> 8) & 0xFF);
        buf[27] = static_cast<uint8_t>(file_words & 0xFF);
        buf[28] = 0xE8; buf[29] = 0x03; buf[30] = 0; buf[31] = 0;   // version 1000 LE
        buf[32] = 5; buf[33] = 0; buf[34] = 0; buf[35] = 0;         // shape type 5 LE
        auto set_le64 = [&](size_t off, double d) {
            uint64_t bits = 0;
            std::memcpy(&bits, &d, sizeof(bits));
            for (int b = 0; b < 8; ++b) {
                buf[off + static_cast<size_t>(b)] = static_cast<uint8_t>((bits >> (8 * b)) & 0xFF);
            }
        };
        set_le64(36, nt > 0 ? xmin : 0.0);
        set_le64(44, nt > 0 ? ymin : 0.0);
        set_le64(52, nt > 0 ? xmax : 0.0);
        set_le64(60, nt > 0 ? ymax : 0.0);
        // z/m ranges stay zero (2D shapefile)
    };
    write_shp_header(shp);
    write_shp_header(shx);

    // --- Build .dbf (dBASE III) ---------------------------------------------
    const uint8_t id_width = 10;
    const uint8_t z_width = 18;
    const uint8_t z_decimals = 8;
    std::vector<uint8_t> dbf;
    const uint16_t header_len = static_cast<uint16_t>(32 + 2 * 32 + 1);
    const uint16_t record_len = static_cast<uint16_t>(1 + id_width + z_width);
    dbf.reserve(static_cast<size_t>(header_len) + nt * record_len + 1);
    dbf.push_back(0x03);            // version: dBASE III without memo
    uint8_t dbf_yy = 0, dbf_mm = 1, dbf_dd = 1;
    current_dbf_yymmdd(dbf_yy, dbf_mm, dbf_dd);
    dbf.push_back(dbf_yy); dbf.push_back(dbf_mm); dbf.push_back(dbf_dd);  // current UTC yymmdd
    for (int i = 0; i < 4; ++i) dbf.push_back(0);               // num records (patched below)
    put_le16(dbf, header_len);
    put_le16(dbf, record_len);
    for (int i = 0; i < 20; ++i) dbf.push_back(0);              // reserved
    put_dbf_field(dbf, "ID", 'N', id_width, 0);
    put_dbf_field(dbf, "Z", 'N', z_width, z_decimals);
    dbf.push_back(0x0D);            // header terminator

    for (size_t i = 0; i < nt; ++i) {
        const TriangTriangle& t = mesh.triangles[i];
        const double zval = (mesh.points[t.a].z + mesh.points[t.b].z
                           + mesh.points[t.c].z) / 3.0;
        dbf.push_back(0x20);        // deletion flag: active record
        const std::string ids = dbf_number(static_cast<double>(i + 1), id_width, 0);
        dbf.insert(dbf.end(), ids.begin(), ids.end());
        const std::string zs = dbf_number(zval, z_width, z_decimals);
        dbf.insert(dbf.end(), zs.begin(), zs.end());
    }
    dbf.push_back(0x1A);            // EOF marker
    // Patch record count (little endian uint32 at offset 4).
    const uint32_t rec_count = static_cast<uint32_t>(nt);
    dbf[4] = static_cast<uint8_t>(rec_count & 0xFF);
    dbf[5] = static_cast<uint8_t>((rec_count >> 8) & 0xFF);
    dbf[6] = static_cast<uint8_t>((rec_count >> 16) & 0xFF);
    dbf[7] = static_cast<uint8_t>((rec_count >> 24) & 0xFF);

    // --- Write sibling files -------------------------------------------------
    auto write_file = [&](const std::filesystem::path& p, const std::vector<uint8_t>& data)
        -> Result<void> {
        std::FILE* f = std::fopen(p.string().c_str(), "wb");
        if (!f) {
            return gs::core::make_error(gs::core::ErrorCode::FileNotFound,
                                        "export_shp: cannot open file for writing",
                                        p.string());
        }
        const size_t w = std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
        if (w != data.size()) {
            return gs::core::make_error(gs::core::ErrorCode::FileNotFound,
                                        "export_shp: short write", p.string());
        }
        return gs::core::ok_result();
    };

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::filesystem::path stem = path.parent_path() / path.stem();
    auto r1 = write_file(path, shp);
    if (!r1) return r1;
    auto r2 = write_file(stem.string() + ".shx", shx);
    if (!r2) return r2;
    auto r3 = write_file(stem.string() + ".dbf", dbf);
    if (!r3) return r3;
    return gs::core::ok_result();
}

// =============================================================================
//  One-shot facade
// =============================================================================
Result<Grid2D> grid_triangulation(std::span<const PipelinePoint> samples,
                                  const GridGeometry& geom,
                                  const TriangConfig& cfg,
                                  JobContext& job) {
    auto model = LinearTriangulation::build(samples, cfg, job);
    if (!model) return model.error();
    return model->grid(geom, job);
}

} // namespace gs::gridding
