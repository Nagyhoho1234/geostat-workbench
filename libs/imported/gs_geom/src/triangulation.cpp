// =============================================================================
//  gs_geom/triangulation.cpp — CGAL-backed Delaunay Triangulation,
//  Voronoi / Thiessen Polygons and Regularized 2D Alpha Shapes (Task T-062).
// =============================================================================

#include "triangulation.hpp"

#include <CGAL/Constrained_Delaunay_triangulation_2.h>
#include <CGAL/Constrained_triangulation_face_base_2.h>
#include <CGAL/Delaunay_triangulation_2.h>
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Triangulation_vertex_base_with_info_2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstddef>
#include <span>
#include <string>

namespace gs::geom {

using gs::core::BBox2D;
using gs::core::ErrorCode;
using gs::core::Point2D;
using gs::core::Result;

namespace {

using Kernel = CGAL::Exact_predicates_inexact_constructions_kernel;
using Vb = CGAL::Triangulation_vertex_base_with_info_2<std::size_t, Kernel>;
using Fb = CGAL::Triangulation_face_base_2<Kernel>;
using Tds = CGAL::Triangulation_data_structure_2<Vb, Fb>;
using Delaunay2 = CGAL::Delaunay_triangulation_2<Kernel, Tds>;
using CdtFb = CGAL::Constrained_triangulation_face_base_2<Kernel>;
using CdtTds = CGAL::Triangulation_data_structure_2<Vb, CdtFb>;
using Cdt2 = CGAL::Constrained_Delaunay_triangulation_2<Kernel, CdtTds, CGAL::Exact_predicates_tag>;
using CgalPoint = Kernel::Point_2;

void compute_circumcircle_2d(const Point2D& a, const Point2D& b, const Point2D& c,
                             Point2D& center, double& radius) noexcept {
    const long double ax = a.x, ay = a.y;
    const long double bx = b.x - ax, by = b.y - ay;
    const long double cx = c.x - ax, cy = c.y - ay;
    const long double d = 2.0L * (bx * cy - by * cx);
    if (std::fabs(d) <= 1e-30L) {
        center = Point2D{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0};
        radius = std::max({std::hypot(center.x - a.x, center.y - a.y),
                           std::hypot(center.x - b.x, center.y - b.y),
                           std::hypot(center.x - c.x, center.y - c.y)});
        return;
    }
    const long double b2 = bx * bx + by * by;
    const long double c2 = cx * cx + cy * cy;
    const long double ux = (cy * b2 - by * c2) / d;
    const long double uy = (bx * c2 - cx * b2) / d;
    center = Point2D{static_cast<double>(ax + ux), static_cast<double>(ay + uy)};
    radius = static_cast<double>(std::hypot(ux, uy));
}

struct ExactPointKey {
    double x;
    double y;
    bool operator<(const ExactPointKey& o) const noexcept {
        if (x != o.x) return x < o.x;
        return y < o.y;
    }
};

[[nodiscard]] double ring_signed_area(std::span<const Point2D> ring) noexcept {
    if (ring.size() < 3) return 0.0;
    double sum = 0.0;
    const std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Point2D& a = ring[i];
        const Point2D& b = ring[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

[[nodiscard]] bool point_in_ring(const Point2D& pt, std::span<const Point2D> ring) noexcept {
    const std::size_t n = ring.size();
    if (n < 3) return false;
    bool inside = false;
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const double xi = ring[i].x, yi = ring[i].y;
        const double xj = ring[j].x, yj = ring[j].y;
        const bool intersects = ((yi > pt.y) != (yj > pt.y)) &&
                                (pt.x < (xj - xi) * (pt.y - yi) / (yj - yi) + xi);
        if (intersects) inside = !inside;
    }
    return inside;
}

// Clip a CCW polygon against half-plane (P - mid) . n >= 0.
[[nodiscard]] std::vector<Point2D> clip_half_plane(const std::vector<Point2D>& poly,
                                                   const Point2D& mid,
                                                   const Point2D& normal) {
    if (poly.empty()) return {};
    std::vector<Point2D> out;
    out.reserve(poly.size() + 2);

    auto eval = [&](const Point2D& p) noexcept -> double {
        return (p.x - mid.x) * normal.x + (p.y - mid.y) * normal.y;
    };

    const std::size_t n = poly.size();
    Point2D prev = poly[n - 1];
    double prev_d = eval(prev);

    for (std::size_t i = 0; i < n; ++i) {
        const Point2D cur = poly[i];
        const double cur_d = eval(cur);
        const bool cur_in = cur_d >= -1e-12;
        const bool prev_in = prev_d >= -1e-12;

        if (cur_in != prev_in) {
            const double denom = prev_d - cur_d;
            if (std::abs(denom) > 1e-30) {
                const double t = std::clamp(prev_d / denom, 0.0, 1.0);
                out.push_back(Point2D{prev.x + t * (cur.x - prev.x),
                                      prev.y + t * (cur.y - prev.y)});
            }
        }
        if (cur_in) {
            out.push_back(cur);
        }
        prev = cur;
        prev_d = cur_d;
    }

    // Remove consecutive near-duplicate vertices.
    std::vector<Point2D> cleaned;
    cleaned.reserve(out.size());
    for (const Point2D& p : out) {
        if (!cleaned.empty()) {
            const double dx = p.x - cleaned.back().x;
            const double dy = p.y - cleaned.back().y;
            if (dx * dx + dy * dy <= 1e-24) continue;
        }
        cleaned.push_back(p);
    }
    while (cleaned.size() > 1) {
        const double dx = cleaned.front().x - cleaned.back().x;
        const double dy = cleaned.front().y - cleaned.back().y;
        if (dx * dx + dy * dy <= 1e-24) {
            cleaned.pop_back();
        } else {
            break;
        }
    }
    if (cleaned.size() < 3) return {};
    return cleaned;
}

struct DedupedSites {
    std::vector<Point2D> points;
    std::vector<std::size_t> source_index;
    std::vector<std::size_t> input_to_unique;
};

[[nodiscard]] Result<DedupedSites> validate_and_dedup(std::span<const Point2D> input) {
    DedupedSites out;
    out.points.reserve(input.size());
    out.source_index.reserve(input.size());
    out.input_to_unique.resize(input.size(), 0);

    std::map<ExactPointKey, std::size_t> seen;
    for (std::size_t i = 0; i < input.size(); ++i) {
        const Point2D p = input[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "non-finite point coordinate",
                                    "index " + std::to_string(i));
        }
        const ExactPointKey key{p.x == 0.0 ? 0.0 : p.x, p.y == 0.0 ? 0.0 : p.y};
        auto [it, inserted] = seen.emplace(key, out.points.size());
        if (inserted) {
            out.points.push_back(Point2D{key.x, key.y});
            out.source_index.push_back(i);
        }
        out.input_to_unique[i] = it->second;
    }

    if (out.points.size() < 3) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "at least 3 distinct points are required",
                                "distinct points: " + std::to_string(out.points.size()));
    }
    return out;
}

[[nodiscard]] Result<VoronoiDiagram> voronoi_impl(
    std::span<const Point2D> coords,
    std::span<const PointFeature> features,
    const VoronoiOptions& options) {
    if (!std::isfinite(options.margin_fraction) || options.margin_fraction < 0.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "Voronoi margin_fraction must be finite and >= 0");
    }
    if (options.bounds.has_value()) {
        const BBox2D& b = *options.bounds;
        if (!std::isfinite(b.xmin) || !std::isfinite(b.xmax) ||
            !std::isfinite(b.ymin) || !std::isfinite(b.ymax) ||
            b.xmax <= b.xmin || b.ymax <= b.ymin) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "Voronoi explicit bounds must be finite with xmax>xmin, ymax>ymin");
        }
    }

    auto dedup = validate_and_dedup(coords);
    if (!dedup) return dedup.error();

    const std::size_t n = dedup->points.size();
    BBox2D clip{};
    if (options.bounds.has_value()) {
        clip = *options.bounds;
    } else {
        double xmin = dedup->points[0].x, xmax = xmin;
        double ymin = dedup->points[0].y, ymax = ymin;
        for (const Point2D& p : dedup->points) {
            xmin = std::min(xmin, p.x);
            xmax = std::max(xmax, p.x);
            ymin = std::min(ymin, p.y);
            ymax = std::max(ymax, p.y);
        }
        double span = std::max(xmax - xmin, ymax - ymin);
        if (span <= 0.0) span = 1.0;
        const double pad = std::max(options.margin_fraction * span, 1e-6 * span);
        clip = BBox2D{xmin - pad, xmax + pad, ymin - pad, ymax + pad};
    }

    Delaunay2 dt;
    std::vector<Delaunay2::Vertex_handle> handles(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto vh = dt.insert(CgalPoint(dedup->points[i].x, dedup->points[i].y));
        vh->info() = i;
        handles[i] = vh;
    }

    const std::vector<Point2D> clip_rect = {
        {clip.xmin, clip.ymin},
        {clip.xmax, clip.ymin},
        {clip.xmax, clip.ymax},
        {clip.xmin, clip.ymax},
    };

    VoronoiDiagram out;
    out.sites = dedup->points;
    out.bounds = clip;
    out.cells.resize(n);

    if (dt.dimension() == 2) {
        for (std::size_t i = 0; i < n; ++i) {
            VoronoiCell& cell = out.cells[i];
            cell.point_index = dedup->source_index[i];
            cell.polygon.id = "Polygon";
            cell.polygon.has_z = false;
            if (!features.empty()) {
                cell.polygon.attributes = features[cell.point_index].attributes;
            }

            std::vector<std::size_t> nbr_local;
            auto vc = dt.incident_vertices(handles[i]);
            auto done = vc;
            if (vc != nullptr) {
                do {
                    if (dt.is_infinite(vc)) {
                        cell.unbounded = true;
                    } else {
                        nbr_local.push_back(vc->info());
                    }
                    ++vc;
                } while (vc != done);
            }

            std::vector<Point2D> poly = clip_rect;
            const Point2D& pi = dedup->points[i];
            for (std::size_t j : nbr_local) {
                const Point2D& pj = dedup->points[j];
                const Point2D mid{0.5 * (pi.x + pj.x), 0.5 * (pi.y + pj.y)};
                const Point2D normal{pi.x - pj.x, pi.y - pj.y};
                poly = clip_half_plane(poly, mid, normal);
                if (poly.empty()) break;
            }

            // Ensure CCW winding and copy into PolygonFeature.
            if (poly.size() >= 3 && ring_signed_area(poly) < 0.0) {
                std::reverse(poly.begin(), poly.end());
            }
            if (poly.size() >= 3 && std::abs(ring_signed_area(poly)) > 1e-18) {
                cell.polygon.vertices.reserve(poly.size());
                for (const Point2D& p : poly) {
                    cell.polygon.vertices.push_back(Vertex{p.x, p.y, 0.0});
                }
            }

            cell.neighbor_sites.reserve(nbr_local.size());
            for (std::size_t j : nbr_local) {
                cell.neighbor_sites.push_back(dedup->source_index[j]);
            }
            std::sort(cell.neighbor_sites.begin(), cell.neighbor_sites.end());
        }
    } else {
        // Collinear sites: all cells are unbounded slabs separated by perpendicular
        // bisectors of consecutive sites along the line.
        std::vector<std::size_t> order(n);
        for (std::size_t i = 0; i < n; ++i) order[i] = i;
        const Point2D& p0 = dedup->points[0];
        const Point2D& p1 = dedup->points[1];
        const double dx = p1.x - p0.x;
        const double dy = p1.y - p0.y;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const double ta = (dedup->points[a].x - p0.x) * dx + (dedup->points[a].y - p0.y) * dy;
            const double tb = (dedup->points[b].x - p0.x) * dx + (dedup->points[b].y - p0.y) * dy;
            return ta < tb;
        });

        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t i = order[k];
            VoronoiCell& cell = out.cells[i];
            cell.point_index = dedup->source_index[i];
            cell.unbounded = true;
            cell.polygon.id = "Polygon";
            cell.polygon.has_z = false;
            if (!features.empty()) {
                cell.polygon.attributes = features[cell.point_index].attributes;
            }

            std::vector<std::size_t> nbr_local;
            if (k > 0) nbr_local.push_back(order[k - 1]);
            if (k + 1 < n) nbr_local.push_back(order[k + 1]);

            std::vector<Point2D> poly = clip_rect;
            const Point2D& pi = dedup->points[i];
            for (std::size_t j : nbr_local) {
                const Point2D& pj = dedup->points[j];
                const Point2D mid{0.5 * (pi.x + pj.x), 0.5 * (pi.y + pj.y)};
                const Point2D normal{pi.x - pj.x, pi.y - pj.y};
                poly = clip_half_plane(poly, mid, normal);
                if (poly.empty()) break;
            }
            if (poly.size() >= 3 && ring_signed_area(poly) < 0.0) {
                std::reverse(poly.begin(), poly.end());
            }
            if (poly.size() >= 3 && std::abs(ring_signed_area(poly)) > 1e-18) {
                for (const Point2D& p : poly) {
                    cell.polygon.vertices.push_back(Vertex{p.x, p.y, 0.0});
                }
            }
            for (std::size_t j : nbr_local) {
                cell.neighbor_sites.push_back(dedup->source_index[j]);
            }
            std::sort(cell.neighbor_sites.begin(), cell.neighbor_sites.end());
        }
    }

    return out;
}

}  // namespace

// =============================================================================
//  Mesh2D helpers
// =============================================================================

std::size_t Mesh2D::edge_count() const noexcept {
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (const Triangle& t : triangles) {
        auto add = [&](std::uint32_t u, std::uint32_t v) {
            edges.emplace(std::min(u, v), std::max(u, v));
        };
        add(t.a, t.b);
        add(t.b, t.c);
        add(t.c, t.a);
    }
    return edges.size();
}

double Mesh2D::area() const noexcept {
    double total = 0.0;
    for (const Triangle& t : triangles) {
        total += triangle_area(*this, t);
    }
    return total;
}

double triangle_area(const Mesh2D& mesh, const Triangle& triangle) noexcept {
    const std::size_t n = mesh.points.size();
    if (triangle.a >= n || triangle.b >= n || triangle.c >= n) return 0.0;
    const Point2D& a = mesh.points[triangle.a];
    const Point2D& b = mesh.points[triangle.b];
    const Point2D& c = mesh.points[triangle.c];
    return 0.5 * std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
}

// =============================================================================
//  Delaunay triangulation
// =============================================================================

Result<Mesh2D> delaunay(std::span<const Point2D> points) {
    auto dedup = validate_and_dedup(points);
    if (!dedup) return dedup.error();

    Mesh2D mesh;
    mesh.points = std::move(dedup->points);
    mesh.source_index = std::move(dedup->source_index);

    Delaunay2 dt;
    for (std::size_t i = 0; i < mesh.points.size(); ++i) {
        auto vh = dt.insert(CgalPoint(mesh.points[i].x, mesh.points[i].y));
        vh->info() = i;
    }

    if (dt.dimension() < 2) {
        return mesh;  // Collinear: valid empty mesh
    }

    std::unordered_map<Delaunay2::Face_handle, std::uint32_t> face_ids;
    std::vector<Delaunay2::Face_handle> faces;
    for (auto fit = dt.finite_faces_begin(); fit != dt.finite_faces_end(); ++fit) {
        const auto id = static_cast<std::uint32_t>(faces.size());
        face_ids.emplace(fit, id);
        faces.push_back(fit);
    }

    mesh.triangles.reserve(faces.size());
    for (const auto& fh : faces) {
        Triangle tri;
        tri.a = static_cast<std::uint32_t>(fh->vertex(0)->info());
        tri.b = static_cast<std::uint32_t>(fh->vertex(1)->info());
        tri.c = static_cast<std::uint32_t>(fh->vertex(2)->info());

        // Enforce CCW orientation (CGAL finite faces are already CCW, guard anyway).
        const Point2D& pa = mesh.points[tri.a];
        const Point2D& pb = mesh.points[tri.b];
        const Point2D& pc = mesh.points[tri.c];
        const double cross = (pb.x - pa.x) * (pc.y - pa.y) - (pc.x - pa.x) * (pb.y - pa.y);
        if (cross < 0.0) {
            std::swap(tri.b, tri.c);
        }

        // CGAL neighbor(k) is opposite vertex(k).
        auto lookup_adj = [&](int opposite_v) -> std::uint32_t {
            auto nf = fh->neighbor(opposite_v);
            if (dt.is_infinite(nf)) return kNoTriangle;
            auto it = face_ids.find(nf);
            return it == face_ids.end() ? kNoTriangle : it->second;
        };
        if (cross >= 0.0) {
            tri.adjacent[0] = lookup_adj(2);  // across (v0, v1) = (a, b)
            tri.adjacent[1] = lookup_adj(0);  // across (v1, v2) = (b, c)
            tri.adjacent[2] = lookup_adj(1);  // across (v2, v0) = (c, a)
        } else {
            tri.adjacent[0] = lookup_adj(1);
            tri.adjacent[1] = lookup_adj(0);
            tri.adjacent[2] = lookup_adj(2);
        }

        const CgalPoint cc = dt.dual(fh);
        tri.circumcenter = Point2D{CGAL::to_double(cc.x()), CGAL::to_double(cc.y())};
        tri.circumradius = std::hypot(tri.circumcenter.x - pa.x, tri.circumcenter.y - pa.y);

        mesh.triangles.push_back(tri);
    }

    return mesh;
}

Result<Mesh2D> triangulate_constrained(std::span<const Point2D> points,
                                       std::span<const ConstraintEdge> constraints) {
    for (std::size_t i = 0; i < constraints.size(); ++i) {
        if (constraints[i].a >= points.size() || constraints[i].b >= points.size()) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "constraint edge endpoint index out of range",
                                    "constraint " + std::to_string(i));
        }
    }

    auto dedup = validate_and_dedup(points);
    if (!dedup) return dedup.error();

    Mesh2D mesh;
    mesh.points = std::move(dedup->points);
    mesh.source_index = std::move(dedup->source_index);

    Cdt2 cdt;
    std::vector<Cdt2::Vertex_handle> handles(mesh.points.size());
    std::unordered_map<Cdt2::Vertex_handle, std::uint32_t> vertex_ids;
    vertex_ids.reserve(mesh.points.size() * 2 + 16);

    for (std::size_t i = 0; i < mesh.points.size(); ++i) {
        auto vh = cdt.insert(CgalPoint(mesh.points[i].x, mesh.points[i].y));
        vh->info() = i;
        handles[i] = vh;
        vertex_ids.emplace(vh, static_cast<std::uint32_t>(i));
    }

    for (const ConstraintEdge& e : constraints) {
        const std::size_t u = dedup->input_to_unique[e.a];
        const std::size_t v = dedup->input_to_unique[e.b];
        if (u == v) continue;
        cdt.insert_constraint(handles[u], handles[v]);
    }

    // Assign indices to any Steiner intersection vertices introduced by crossing constraints.
    for (auto vit = cdt.finite_vertices_begin(); vit != cdt.finite_vertices_end(); ++vit) {
        if (vertex_ids.find(vit) == vertex_ids.end()) {
            const auto new_id = static_cast<std::uint32_t>(mesh.points.size());
            const CgalPoint& pt = vit->point();
            mesh.points.push_back(Point2D{CGAL::to_double(pt.x()), CGAL::to_double(pt.y())});
            mesh.source_index.push_back(kInvalidSourceIndex);
            vit->info() = new_id;
            vertex_ids.emplace(vit, new_id);
        }
    }

    if (cdt.dimension() < 2) {
        return mesh;
    }

    std::unordered_map<Cdt2::Face_handle, std::uint32_t> face_ids;
    std::vector<Cdt2::Face_handle> faces;
    for (auto fit = cdt.finite_faces_begin(); fit != cdt.finite_faces_end(); ++fit) {
        const auto id = static_cast<std::uint32_t>(faces.size());
        face_ids.emplace(fit, id);
        faces.push_back(fit);
    }

    mesh.triangles.reserve(faces.size());
    for (const auto& fh : faces) {
        Triangle tri;
        tri.a = vertex_ids.at(fh->vertex(0));
        tri.b = vertex_ids.at(fh->vertex(1));
        tri.c = vertex_ids.at(fh->vertex(2));

        const Point2D& pa = mesh.points[tri.a];
        const Point2D& pb = mesh.points[tri.b];
        const Point2D& pc = mesh.points[tri.c];
        const double cross = (pb.x - pa.x) * (pc.y - pa.y) - (pc.x - pa.x) * (pb.y - pa.y);
        if (cross < 0.0) {
            std::swap(tri.b, tri.c);
        }

        auto lookup_adj = [&](int opposite_v) -> std::uint32_t {
            auto nf = fh->neighbor(opposite_v);
            if (cdt.is_infinite(nf)) return kNoTriangle;
            auto it = face_ids.find(nf);
            return it == face_ids.end() ? kNoTriangle : it->second;
        };
        if (cross >= 0.0) {
            tri.adjacent[0] = lookup_adj(2);
            tri.adjacent[1] = lookup_adj(0);
            tri.adjacent[2] = lookup_adj(1);
        } else {
            tri.adjacent[0] = lookup_adj(1);
            tri.adjacent[1] = lookup_adj(0);
            tri.adjacent[2] = lookup_adj(2);
        }

        compute_circumcircle_2d(mesh.points[tri.a], mesh.points[tri.b], mesh.points[tri.c],
                                tri.circumcenter, tri.circumradius);
        mesh.triangles.push_back(tri);
    }

    return mesh;
}

Result<Mesh2D> triangulate_constrained(std::span<const Point2D> points,
                                       std::span<const PolylineFeature> breaklines) {
    std::vector<Point2D> all_points(points.begin(), points.end());
    std::vector<ConstraintEdge> edges;
    for (std::size_t bi = 0; bi < breaklines.size(); ++bi) {
        const auto& verts = breaklines[bi].vertices;
        if (verts.size() < 2) continue;
        const std::size_t base = all_points.size();
        for (const Vertex& v : verts) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "breakline contains non-finite coordinate",
                                        "breakline " + std::to_string(bi));
            }
            all_points.push_back(Point2D{v.x, v.y});
        }
        for (std::size_t k = 0; k + 1 < verts.size(); ++k) {
            edges.push_back(ConstraintEdge{base + k, base + k + 1});
        }
    }
    return triangulate_constrained(std::span<const Point2D>(all_points),
                                   std::span<const ConstraintEdge>(edges));
}

std::vector<PolygonFeature> triangulation_polygons(const Mesh2D& mesh) {
    std::vector<PolygonFeature> out;
    out.reserve(mesh.triangles.size());
    for (const Triangle& t : mesh.triangles) {
        PolygonFeature poly;
        poly.id = "Polygon";
        poly.has_z = false;
        const Point2D& a = mesh.points[t.a];
        const Point2D& b = mesh.points[t.b];
        const Point2D& c = mesh.points[t.c];
        poly.vertices = {
            Vertex{a.x, a.y, 0.0},
            Vertex{b.x, b.y, 0.0},
            Vertex{c.x, c.y, 0.0},
        };
        out.push_back(std::move(poly));
    }
    return out;
}

// =============================================================================
//  Voronoi / Thiessen polygons
// =============================================================================

Result<VoronoiDiagram> voronoi(std::span<const PointFeature> points, VoronoiOptions options) {
    std::vector<Point2D> coords;
    coords.reserve(points.size());
    for (const PointFeature& f : points) {
        coords.push_back(f.position);
    }
    return voronoi_impl(coords, points, options);
}

Result<VoronoiDiagram> voronoi(std::span<const Point2D> points, VoronoiOptions options) {
    return voronoi_impl(points, {}, options);
}

// =============================================================================
//  Alpha Shape helpers & builder
// =============================================================================

double AlphaShapeRegion::outer_area() const noexcept {
    return std::abs(ring_signed_area(outer));
}

double AlphaShapeRegion::hole_area() const noexcept {
    double sum = 0.0;
    for (const auto& h : holes) {
        sum += std::abs(ring_signed_area(h));
    }
    return sum;
}

double AlphaShapeRegion::area() const noexcept {
    return std::max(0.0, outer_area() - hole_area());
}

std::size_t AlphaShape::hole_count() const noexcept {
    std::size_t cnt = 0;
    for (const auto& r : regions) cnt += r.holes.size();
    return cnt;
}

std::size_t AlphaShape::boundary_count() const noexcept {
    return regions.size() + hole_count();
}

double AlphaShape::area() const noexcept {
    double sum = 0.0;
    for (const auto& r : regions) sum += r.area();
    return sum;
}

Result<AlphaShape> alpha_shape(std::span<const Point2D> points, double alpha) {
    if (!std::isfinite(alpha) || alpha <= 0.0) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "alpha must be finite and > 0");
    }

    auto mesh_res = delaunay(points);
    if (!mesh_res) return mesh_res.error();
    const Mesh2D& mesh = *mesh_res;

    AlphaShape out;
    out.alpha = alpha;
    out.points = mesh.points;
    if (mesh.triangles.empty()) return out;

    const std::size_t nt = mesh.triangles.size();
    std::vector<bool> active(nt, false);
    std::size_t active_count = 0;
    for (std::size_t i = 0; i < nt; ++i) {
        if (mesh.triangles[i].circumradius <= alpha + 1e-12 * alpha) {
            active[i] = true;
            ++active_count;
        }
    }
    if (active_count == 0) return out;

    // Collect directed boundary edges (u -> v) of active CCW triangles.
    struct DirEdge {
        std::uint32_t u;
        std::uint32_t v;
        bool used{false};
    };
    std::vector<DirEdge> boundary_edges;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> outgoing;

    auto maybe_add = [&](std::uint32_t u, std::uint32_t v, std::uint32_t adj) {
        if (adj == kNoTriangle || !active[adj]) {
            const std::size_t idx = boundary_edges.size();
            boundary_edges.push_back(DirEdge{u, v, false});
            outgoing[u].push_back(idx);
        }
    };

    for (std::size_t i = 0; i < nt; ++i) {
        if (!active[i]) continue;
        const Triangle& t = mesh.triangles[i];
        maybe_add(t.a, t.b, t.adjacent[0]);
        maybe_add(t.b, t.c, t.adjacent[1]);
        maybe_add(t.c, t.a, t.adjacent[2]);
    }

    // Chain directed boundary edges into closed loops. At pinch vertices (out-degree > 1),
    // pick the sharpest right-hand turn (smallest clockwise turn from the reverse incoming dir)
    // so interior faces stay on the left and loops do not self-cross.
    std::vector<std::vector<Point2D>> outers;
    std::vector<std::vector<Point2D>> holes;

    constexpr double kTwoPi = 2.0 * std::numbers::pi_v<double>;
    for (std::size_t start_e = 0; start_e < boundary_edges.size(); ++start_e) {
        if (boundary_edges[start_e].used) continue;

        std::vector<Point2D> ring;
        std::size_t cur_e = start_e;
        const std::uint32_t start_v = boundary_edges[start_e].u;

        std::size_t guard = 0;
        while (guard++ <= boundary_edges.size()) {
            boundary_edges[cur_e].used = true;
            const std::uint32_t u = boundary_edges[cur_e].u;
            const std::uint32_t v = boundary_edges[cur_e].v;
            ring.push_back(mesh.points[u]);
            if (v == start_v) break;

            auto it = outgoing.find(v);
            if (it == outgoing.end()) break;

            const Point2D& pu = mesh.points[u];
            const Point2D& pv = mesh.points[v];
            const double back_angle = std::atan2(pu.y - pv.y, pu.x - pv.x);

            std::size_t best_next = std::numeric_limits<std::size_t>::max();
            double best_cw = std::numeric_limits<double>::infinity();
            for (std::size_t cand : it->second) {
                if (boundary_edges[cand].used) continue;
                const Point2D& pw = mesh.points[boundary_edges[cand].v];
                const double out_angle = std::atan2(pw.y - pv.y, pw.x - pv.x);
                double cw = back_angle - out_angle;
                while (cw <= 0.0) cw += kTwoPi;
                while (cw > kTwoPi) cw -= kTwoPi;
                if (cw < best_cw) {
                    best_cw = cw;
                    best_next = cand;
                }
            }
            if (best_next == std::numeric_limits<std::size_t>::max()) break;
            cur_e = best_next;
        }

        if (ring.size() < 3) continue;
        const double sa = ring_signed_area(ring);
        if (sa > 1e-18) {
            outers.push_back(std::move(ring));
        } else if (sa < -1e-18) {
            holes.push_back(std::move(ring));
        }
    }

    // Build regions from outer rings and assign each hole to the smallest-area
    // enclosing outer ring.
    out.regions.reserve(outers.size());
    std::vector<double> outer_areas;
    outer_areas.reserve(outers.size());
    for (auto& o : outers) {
        AlphaShapeRegion reg;
        reg.outer = std::move(o);
        outer_areas.push_back(reg.outer_area());
        out.regions.push_back(std::move(reg));
    }

    for (auto& h : holes) {
        // Test using an interior-biased point or centroid/midpoint of first edge.
        // Pick a vertex of the hole that is strictly inside an outer ring, or
        // midpoint of edge 0 if vertices touch a shared boundary.
        std::size_t best_region = std::numeric_limits<std::size_t>::max();
        double best_area = std::numeric_limits<double>::infinity();
        const Point2D probe{
            0.5 * (h[0].x + h[1].x),
            0.5 * (h[0].y + h[1].y),
        };
        for (std::size_t ri = 0; ri < out.regions.size(); ++ri) {
            bool inside = point_in_ring(probe, out.regions[ri].outer);
            if (!inside) {
                // Fallback: test any hole vertex not coinciding with outer vertices.
                for (const Point2D& hv : h) {
                    if (point_in_ring(hv, out.regions[ri].outer)) {
                        inside = true;
                        break;
                    }
                }
            }
            if (inside && outer_areas[ri] < best_area) {
                best_area = outer_areas[ri];
                best_region = ri;
            }
        }
        if (best_region != std::numeric_limits<std::size_t>::max()) {
            out.regions[best_region].holes.push_back(std::move(h));
        }
    }

    return out;
}

}  // namespace gs::geom
