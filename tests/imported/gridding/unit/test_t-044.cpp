// =============================================================================
//  tests/unit/test_t-044.cpp -- Task T-044:
//  Natural Neighbor (Sibson Voronoi area stealing) &
//  Triangulation with Linear Interpolation.
// =============================================================================

#include "grid_natneigh.hpp"
#include "grid_triang.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <string>
#include <vector>
#include <algorithm>
#include <iterator>
#include <sstream>
#include <system_error>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;

namespace {

PipelinePoint P(double x, double y, double z) { return PipelinePoint{x, y, z}; }

// Deterministic sample set: 7x7 jittered lattice over [0, 6]^2.
std::vector<PipelinePoint> lattice(int n = 7, double side = 6.0) {
    std::vector<PipelinePoint> pts;
    pts.reserve(static_cast<size_t>(n) * static_cast<size_t>(n));
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            const double u = static_cast<double>(i) / static_cast<double>(n - 1);
            const double v = static_cast<double>(j) / static_cast<double>(n - 1);
            const double jx = 0.05 * std::sin(12.9898 * double(i + 3 * j + 1));
            const double jy = 0.05 * std::cos(78.233 * double(i + 3 * j + 1));
            pts.push_back(P(side * u + jx, side * v + jy, 0.0));
        }
    }
    return pts;
}

double plane(double x, double y) { return 2.0 + 0.5 * x - 0.8 * y; }

std::vector<PipelinePoint> plane_samples(int n = 7, double side = 6.0) {
    auto pts = lattice(n, side);
    for (auto& p : pts) p.z = plane(p.x, p.y);
    return pts;
}

} // namespace

// =============================================================================
//  Predicates / mesh construction
// =============================================================================
TEST_CASE("T-044: orient2d / incircle predicates", "[t-044]") {
    const Point2D a{0, 0}, b{1, 0}, c{0, 1};
    CHECK(mesh_orient2d(a, b, c) == Approx(1.0));
    CHECK(mesh_orient2d(a, c, b) == Approx(-1.0));
    CHECK(mesh_orient2d(a, b, Point2D{2, 0}) == Approx(0.0));

    // Circumcircle of (0,0),(1,0),(0,1) has center (0.5,0.5), r^2 = 0.5.
    CHECK(mesh_incircle(Point2D{0.5, 0.5}, a, b, c) > 0.0);
    CHECK(mesh_incircle(Point2D{3, 3}, a, b, c) < 0.0);

    const Point2D cc = mesh_circumcenter(a, b, c);
    CHECK(cc.x == Approx(0.5));
    CHECK(cc.y == Approx(0.5));
    const Point2D bad = mesh_circumcenter(a, b, Point2D{2, 0});
    CHECK(std::isinf(bad.x));
}

TEST_CASE("T-044: Delaunay mesh over a square lattice", "[t-044]") {
    auto pts = lattice(5, 4.0);
    auto mesh = build_delaunay_mesh(pts);
    REQUIRE(mesh.has_value());
    CHECK(mesh->vertex_count() == pts.size());
    // Euler identity for a triangulation: T = 2n - 2 - h, where h is the number
    // of hull vertices. Count h from the boundary half-edges reported below.
    size_t boundary_half_edges_pre = 0;
    for (const auto& ad : mesh->adjacency)
        for (int nb : ad)
            if (nb < 0) ++boundary_half_edges_pre;
    CHECK(mesh->triangle_count() == 2 * pts.size() - 2 - boundary_half_edges_pre);

    // Every triangle CCW with positive area.
    for (const auto& t : mesh->triangles) {
        const double area2 = mesh_orient2d(Point2D{pts[t.a].x, pts[t.a].y}, Point2D{pts[t.b].x, pts[t.b].y}, Point2D{pts[t.c].x, pts[t.c].y});
        CHECK(area2 > 0.0);
    }
    // Adjacency is symmetric.
    for (size_t ti = 0; ti < mesh->triangles.size(); ++ti) {
        for (int k = 0; k < 3; ++k) {
            const int nb = mesh->adjacency[ti][static_cast<size_t>(k)];
            if (nb >= 0) {
                bool back = false;
                for (int kk = 0; kk < 3; ++kk) {
                    if (mesh->adjacency[static_cast<size_t>(nb)]
                                       [static_cast<size_t>(kk)] == int(ti)) {
                        back = true;
                    }
                }
                CHECK(back);
            }
        }
    }
    const size_t boundary_half_edges = [&] {
        size_t c = 0;
        for (const auto& ad : mesh->adjacency)
            for (int nb : ad)
                if (nb < 0) ++c;
        return c;
    }();
    CHECK(boundary_half_edges == 7);

    // Collinear input -> no triangles.
    std::vector<PipelinePoint> col;
    for (int i = 0; i < 5; ++i) col.push_back(P(i, 2.0 * i, 1.0));
    auto cm = build_delaunay_mesh(col);
    REQUIRE(cm.has_value());
    CHECK(cm->triangle_count() == 0);
}

// =============================================================================
//  Linear triangulation
// =============================================================================
TEST_CASE("T-044: linear triangulation is exact at nodes and reproduces planes", "[t-044]") {
    auto samples = plane_samples();
    TriangConfig cfg;
    auto model = LinearTriangulation::build(samples, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->ready());
    CHECK(model->size() == samples.size());
    CHECK(model->stats().triangle_count == model->triangles().size());
    CHECK(model->stats().triangle_count > 0);

    // Exact at every node.
    for (const auto& p : samples) {
        CHECK(model->evaluate(p.x, p.y) == Approx(p.z).margin(1e-9));
        CHECK(model->contains(p.x, p.y));
    }

    // Planes are reproduced everywhere inside the hull.
    for (int j = 1; j < 9; ++j) {
        for (int i = 1; i < 9; ++i) {
            const double x = 0.6 * i;
            const double y = 0.6 * j;
            if (!model->contains(x, y)) continue;
            CHECK(model->evaluate(x, y) == Approx(plane(x, y)).margin(1e-9));
        }
    }

    // Outside the convex hull -> NoData.
    CHECK_FALSE(model->contains(-1.0, 3.0));
    CHECK(model->evaluate(-1.0, 3.0) == gs::core::kNoDataValue);
    CHECK(model->evaluate(100.0, 100.0) == gs::core::kNoDataValue);
    CHECK(model->evaluate(std::numeric_limits<double>::quiet_NaN(), 1.0)
          == gs::core::kNoDataValue);

    // Near-hull interior points just inside the bounding corner of the lattice
    // must be NoData if outside the triangulated hull (corner is a hull vertex).
    CHECK(model->evaluate(6.5, 6.5) == gs::core::kNoDataValue);
}

TEST_CASE("T-044: linear triangulation on a single triangle", "[t-044]") {
    std::vector<PipelinePoint> tri = {P(0, 0, 1.0), P(2, 0, 2.0), P(0, 2, 4.0)};
    TriangConfig cfg;
    auto model = LinearTriangulation::build(tri, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->triangles().size() == 1);
    CHECK(model->evaluate(0.0, 0.0) == Approx(1.0).margin(1e-12));
    CHECK(model->evaluate(2.0, 0.0) == Approx(2.0).margin(1e-12));
    CHECK(model->evaluate(0.0, 2.0) == Approx(4.0).margin(1e-12));
    // Centroid: z = (1+2+4)/3 = 7/3
    CHECK(model->evaluate(2.0 / 3.0, 2.0 / 3.0) == Approx(7.0 / 3.0).margin(1e-10));
    CHECK(model->evaluate(1.0, 1.0) == Approx(3.0).margin(1e-10));
    // Outside.
    CHECK(model->evaluate(2.0, 2.0) == gs::core::kNoDataValue);
    CHECK(model->evaluate(-0.1, 0.0) == gs::core::kNoDataValue);
    // Edge point.
    CHECK(model->evaluate(1.0, 0.0) == Approx(1.5).margin(1e-10));
}

TEST_CASE("T-044: linear triangulation grid raster & NoData outside hull", "[t-044]") {
    auto samples = plane_samples();
    TriangConfig cfg;
    JobContext job;
    GridGeometry geom{13, 17, 0.0, 6.0, 0.0, 6.0};
    auto g = grid_triangulation(samples, geom, cfg, job);
    REQUIRE(g.has_value());
    CHECK(g->z.size() == 13u * 17u);
    // Node (0,0) is inside the hull only if the sample lattice covers (0,0).
    // The hull here extends slightly beyond [0,6]^2 due to jitter, so all
    // corner nodes at exactly 0/6 may or may not be inside; every interior node
    // is definitely inside.
    for (uint64_t r = 1; r + 1 < geom.rows; ++r) {
        for (uint64_t c = 1; c + 1 < geom.cols; ++c) {
            const double x = geom.x_at(c);
            const double y = geom.y_at(r);
            CHECK(g->at(r, c) == Approx(plane(x, y)).margin(1e-8));
        }
    }
    CHECK(g->nodata_count < g->z.size());

    // Orientation: row 0 = ymin, col 0 = xmin. z = 2 + 0.5x - 0.8y.
    const uint64_t rmid = geom.rows / 2, cmid = geom.cols / 2;
    CHECK(g->at(rmid, cmid + 1) > g->at(rmid, cmid));           // increases along +x
    CHECK(g->at(rmid + 1, cmid) < g->at(rmid, cmid));           // decreases along +y

    // zmin/zmax/nodata consistent.
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    uint64_t nd = 0;
    for (double v : g->z) {
        if (gs::core::is_nodata(v)) { ++nd; continue; }
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    CHECK(g->nodata_count == nd);
    CHECK(g->zmin == Approx(lo));
    CHECK(g->zmax == Approx(hi));

    // A grid completely outside the hull is all NoData but still valid.
    GridGeometry far{4, 4, 100.0, 103.0, 100.0, 103.0};
    auto fg = grid_triangulation(samples, far, cfg, job);
    REQUIRE(fg.has_value());
    CHECK(fg->nodata_count == 16u);
    CHECK(fg->zmin == Approx(0.0));
    CHECK(fg->zmax == Approx(0.0));

    // Invalid geometry -> error.
    GridGeometry bad{0, 0, 0, 0, 0, 0};
    auto bg = grid_triangulation(samples, bad, cfg, job);
    REQUIRE_FALSE(bg.has_value());
    CHECK(bg.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-044: linear triangulation preprocessing & error paths", "[t-044]") {
    std::vector<PipelinePoint> pts = plane_samples();
    pts.push_back(P(std::numeric_limits<double>::quiet_NaN(), 1.0, 2.0));
    pts.push_back(pts[0]);           // exact duplicate of an existing sample
    TriangConfig cfg;
    auto model = LinearTriangulation::build(pts, cfg);
    REQUIRE(model.has_value());
    CHECK(model->stats().input_count == pts.size());
    CHECK(model->stats().dropped_nonfinite == 1);
    CHECK(model->stats().dropped_duplicates >= 1);

    // Duplicate of an exact sample coordinate.
    auto dups = plane_samples();
    dups.push_back(dups[0]);
    auto m2 = LinearTriangulation::build(dups, cfg);
    REQUIRE(m2.has_value());
    CHECK(m2->stats().dropped_duplicates == 1);
    CHECK(m2->size() == plane_samples().size());

    // Too few samples.
    std::vector<PipelinePoint> few = {P(0, 0, 1), P(1, 1, 2)};
    auto bf = LinearTriangulation::build(few, cfg);
    REQUIRE_FALSE(bf.has_value());
    CHECK(bf.error().code == ErrorCode::InvalidArgument);

    // Collinear samples.
    std::vector<PipelinePoint> col;
    for (int i = 0; i < 5; ++i) col.push_back(P(i, 2.0 * i, 1.0 + i));
    auto bc = LinearTriangulation::build(col, cfg);
    REQUIRE_FALSE(bc.has_value());
    CHECK(bc.error().code == ErrorCode::InvalidArgument);

    // Invalid config.
    TriangConfig badcfg;
    badcfg.duplicate_tolerance = -1.0;
    auto bv = LinearTriangulation::build(plane_samples(), badcfg);
    REQUIRE_FALSE(bv.has_value());
    CHECK(bv.error().code == ErrorCode::InvalidArgument);

    // Non-finite samples rejected.
    std::vector<PipelinePoint> nan_pts = {P(0, 0, 1), P(1, 0, std::nan("")), P(0, 1, 2)};
    TriangConfig no_filter;
    no_filter.remove_nonfinite = false;
    auto bn = LinearTriangulation::build(nan_pts, no_filter);
    REQUIRE_FALSE(bn.has_value());
    CHECK(bn.error().code == ErrorCode::InvalidArgument);

    // Batch evaluate: size mismatch & cancellation.
    auto model2 = LinearTriangulation::build(plane_samples(), cfg);
    REQUIRE(model2.has_value());
    std::vector<Point2D> q = {Point2D{1.0, 1.0}, Point2D{2.0, 2.0}};
    std::vector<double> out(1, 0.0);
    JobContext job;
    auto r = model2->evaluate(q, out, job);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);

    out.assign(2, 0.0);
    auto rok = model2->evaluate(q, out, job);
    REQUIRE(rok.has_value());
    CHECK(out[0] == Approx(plane(1.0, 1.0)).margin(1e-9));
    CHECK(out[1] == Approx(plane(2.0, 2.0)).margin(1e-9));

    JobContext cancelled;
    cancelled.request_cancel();
    auto rc = model2->evaluate(q, out, cancelled);
    REQUIRE_FALSE(rc.has_value());
    CHECK(rc.error().code == ErrorCode::Cancelled);

    // Not-built model.
    LinearTriangulation unbuilt;
    auto ru = unbuilt.evaluate(q, out, job);
    REQUIRE_FALSE(ru.has_value());
    CHECK(ru.error().code == ErrorCode::InvalidArgument);
    CHECK(unbuilt.evaluate(0, 0) == gs::core::kNoDataValue);
    GridGeometry geom{3, 3, 0, 2, 0, 2};
    auto gu = unbuilt.grid(geom, job);
    REQUIRE_FALSE(gu.has_value());
}

// =============================================================================
//  Mesh export
// =============================================================================
TEST_CASE("T-044: triangle mesh export to .BLN and .SHP", "[t-044]") {
    auto samples = plane_samples(5, 4.0);
    TriangConfig cfg;
    auto model = LinearTriangulation::build(samples, cfg);
    REQUIRE(model.has_value());
    const size_t nt = model->triangles().size();
    REQUIRE(nt > 0);

    auto text = model->to_bln();
    REQUIRE(text.has_value());
    // Each triangle: header line "4,0" + 4 vertex lines (3D).
    size_t header_lines = 0, total_lines = 0;
    {
        std::stringstream ss(*text);
        std::string line;
        while (std::getline(ss, line)) {
            ++total_lines;
            if (line.rfind("4,", 0) == 0) ++header_lines;
        }
    }
    CHECK(header_lines == nt);
    CHECK(total_lines == nt * 5);
    // 2D export has 3 coordinate lines (header + x,y only).
    MeshExportOptions o2;
    o2.include_z = false;
    auto text2 = model->to_bln(o2);
    REQUIRE(text2.has_value());

    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "gs_t044_export";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    const auto bln_path = dir / "mesh.bln";
    auto wb = model->export_bln(bln_path);
    REQUIRE(wb.has_value());
    CHECK(std::filesystem::exists(bln_path));
    {
        std::ifstream in(bln_path, std::ios::binary);
        REQUIRE(in.good());
        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        CHECK(content == *text);
        // First line is a valid closed polygon header.
        CHECK(content.rfind("4,0\n", 0) == 0);
    }

    const auto shp_path = dir / "mesh.shp";
    auto ws = model->export_shp(shp_path);
    REQUIRE(ws.has_value());
    CHECK(std::filesystem::exists(shp_path));
    CHECK(std::filesystem::exists(dir / "mesh.shx"));
    CHECK(std::filesystem::exists(dir / "mesh.dbf"));
    CHECK(std::filesystem::file_size(shp_path) > 100);

    // Verify shapefile header: file code 9994 BE, shape type 5 at offset 32.
    {
        std::ifstream in(shp_path, std::ios::binary);
        std::vector<uint8_t> hdr(100);
        in.read(reinterpret_cast<char*>(hdr.data()), 100);
        CHECK(hdr[2] == 0x27);
        CHECK(hdr[3] == 0x0A);
        CHECK(hdr[32] == 5);
        // File length (16-bit words) matches actual size.
        const uint32_t words = (uint32_t(hdr[24]) << 24) | (uint32_t(hdr[25]) << 16)
                             | (uint32_t(hdr[26]) << 8) | uint32_t(hdr[27]);
        CHECK(uint64_t(words) * 2 == std::filesystem::file_size(shp_path));
    }
    // Verify .shx length and record count.
    {
        std::ifstream in(dir / "mesh.shx", std::ios::binary);
        std::vector<uint8_t> hdr(100);
        in.read(reinterpret_cast<char*>(hdr.data()), 100);
        const uint32_t words = (uint32_t(hdr[24]) << 24) | (uint32_t(hdr[25]) << 16)
                             | (uint32_t(hdr[26]) << 8) | uint32_t(hdr[27]);
        CHECK(uint64_t(words) * 2 == std::filesystem::file_size(dir / "mesh.shx"));
        CHECK(std::filesystem::file_size(dir / "mesh.shx") == 100 + nt * 8);
    }
    // Verify .dbf record count.
    {
        std::ifstream in(dir / "mesh.dbf", std::ios::binary);
        std::vector<uint8_t> hdr(32);
        in.read(reinterpret_cast<char*>(hdr.data()), 32);
        const uint32_t nrec = uint32_t(hdr[4]) | (uint32_t(hdr[5]) << 8)
                            | (uint32_t(hdr[6]) << 16) | (uint32_t(hdr[7]) << 24);
        CHECK(nrec == nt);
    }

    std::filesystem::remove_all(dir, ec);

    // Unbuilt model export errors.
    LinearTriangulation unbuilt;
    CHECK_FALSE(unbuilt.to_bln().has_value());
    CHECK_FALSE(unbuilt.export_bln(dir / "x.bln").has_value());
    CHECK_FALSE(unbuilt.export_shp(dir / "x.shp").has_value());
}

// =============================================================================
//  Natural Neighbor
// =============================================================================
TEST_CASE("T-044: natural neighbor exact at nodes, constant reproduction", "[t-044]") {
    auto samples = plane_samples();
    NatNeighConfig cfg;
    auto model = NaturalNeighbor::build(samples, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->ready());
    CHECK(model->size() == samples.size());
    CHECK(model->stats().triangle_count > 0);

    for (const auto& p : samples) {
        CHECK(model->evaluate(p.x, p.y) == Approx(p.z).margin(1e-9));
        CHECK(model->contains(p.x, p.y));
    }

    // Outside hull -> NoData.
    CHECK(model->evaluate(-1.0, 3.0) == gs::core::kNoDataValue);
    CHECK(model->evaluate(50.0, 50.0) == gs::core::kNoDataValue);
    CHECK(model->evaluate(std::numeric_limits<double>::quiet_NaN(), 1.0)
          == gs::core::kNoDataValue);
    CHECK_FALSE(model->contains(-0.5, -0.5));

    // Constant data reproduces the constant.
    auto cs = lattice(6, 5.0);
    for (auto& p : cs) p.z = 7.25;
    auto cm = NaturalNeighbor::build(cs, cfg);
    REQUIRE(cm.has_value());
    for (int j = 1; j < 8; ++j) {
        for (int i = 1; i < 8; ++i) {
            const double x = 5.0 * i / 8.0;
            const double y = 5.0 * j / 8.0;
            if (!cm->contains(x, y)) continue;
            CHECK(cm->evaluate(x, y) == Approx(7.25).margin(1e-8));
        }
    }

    // Bounded by the data range (all weights non-negative).
    auto zs = lattice(7, 6.0);
    double zmin = 1e300, zmax = -1e300;
    for (size_t i = 0; i < zs.size(); ++i) {
        const double z = std::sin(0.9 * double(i)) * 3.0 + double(i % 5);
        zs[i].z = z;
        zmin = std::min(zmin, z);
        zmax = std::max(zmax, z);
    }
    auto bm = NaturalNeighbor::build(zs, cfg);
    REQUIRE(bm.has_value());
    for (int j = 0; j <= 20; ++j) {
        for (int i = 0; i <= 20; ++i) {
            const double x = 6.0 * i / 20.0;
            const double y = 6.0 * j / 20.0;
            const double z = bm->evaluate(x, y);
            if (!bm->contains(x, y)) {
                CHECK(z == gs::core::kNoDataValue);
                continue;
            }
            CHECK(z >= zmin - 1e-9);
            CHECK(z <= zmax + 1e-9);
        }
    }
}

TEST_CASE("T-044: natural neighbor reproduces a linear function inside the hull", "[t-044]") {
    // Sibson's interpolant is linear-precise: for f linear in x,y, the
    // area-weighted average equals f(q) since q is the area-weighted centroid
    // of the stolen areas relative to the neighbors.
    auto samples = plane_samples(7, 6.0);
    NatNeighConfig cfg;
    auto model = NaturalNeighbor::build(samples, cfg);
    REQUIRE(model.has_value());

    double max_err = 0.0;
    int checked = 0;
    for (int j = 1; j < 12; ++j) {
        for (int i = 1; i < 12; ++i) {
            const double x = 0.5 * i;
            const double y = 0.5 * j;
            if (!model->contains(x, y)) continue;
            const double got = model->evaluate(x, y);
            REQUIRE_FALSE(gs::core::is_nodata(got));
            max_err = std::max(max_err, std::fabs(got - plane(x, y)));
            ++checked;
        }
    }
    CHECK(checked > 20);
    CHECK(max_err <= 1e-6);
}

TEST_CASE("T-044: natural neighbor on a single triangle equals barycentric", "[t-044]") {
    std::vector<PipelinePoint> tri = {P(0, 0, 1.0), P(2, 0, 2.0), P(0, 2, 4.0)};
    NatNeighConfig cfg;
    auto model = NaturalNeighbor::build(tri, cfg);
    REQUIRE(model.has_value());
    REQUIRE(model->triangles().size() == 1);
    // Inside a single triangle the natural neighbor interpolant is the linear
    // barycentric interpolant (the three stolen areas are the barycentric
    // sub-areas).
    CHECK(model->evaluate(2.0 / 3.0, 2.0 / 3.0) == Approx(7.0 / 3.0).margin(1e-9));
    CHECK(model->evaluate(0.5, 0.5) == Approx(2.0).margin(1e-9));
    CHECK(model->evaluate(0.0, 0.0) == Approx(1.0).margin(1e-12));
    CHECK(model->evaluate(2.0, 0.0) == Approx(2.0).margin(1e-12));
    CHECK(model->evaluate(0.0, 2.0) == Approx(4.0).margin(1e-12));
    CHECK(model->evaluate(2.0, 2.0) == gs::core::kNoDataValue);
}

TEST_CASE("T-044: natural neighbor grid raster & orientation", "[t-044]") {
    auto samples = plane_samples();
    NatNeighConfig cfg;
    JobContext job;
    GridGeometry geom{13, 17, 0.0, 6.0, 0.0, 6.0};
    auto g = grid_natural_neighbor(samples, geom, cfg, job);
    REQUIRE(g.has_value());
    CHECK(g->z.size() == 13u * 17u);
    CHECK(g->nodata_count < g->z.size());

    // Interior nodes reproduce the plane (Sibson is linear-precise).
    for (uint64_t r = 1; r + 1 < geom.rows; ++r) {
        for (uint64_t c = 1; c + 1 < geom.cols; ++c) {
            const double x = geom.x_at(c);
            const double y = geom.y_at(r);
            CHECK(g->at(r, c) == Approx(plane(x, y)).margin(1e-6));
        }
    }
    // Row 0 = ymin, col 0 = xmin.
    const uint64_t rmid = geom.rows / 2, cmid = geom.cols / 2;
    CHECK(g->at(rmid, cmid + 1) > g->at(rmid, cmid));
    CHECK(g->at(rmid + 1, cmid) < g->at(rmid, cmid));

    // Grid completely outside the hull -> all NoData.
    GridGeometry far{3, 3, 100.0, 102.0, 100.0, 102.0};
    auto fg = grid_natural_neighbor(samples, far, cfg, job);
    REQUIRE(fg.has_value());
    CHECK(fg->nodata_count == 9u);

    // Invalid geometry.
    GridGeometry bad{0, 0, 0, 0, 0, 0};
    auto bg = grid_natural_neighbor(samples, bad, cfg, job);
    REQUIRE_FALSE(bg.has_value());
    CHECK(bg.error().code == ErrorCode::InvalidArgument);

    // Direct evaluate at a grid node matches the raster value.
    const double direct = g->at(rmid, cmid);
    auto model = NaturalNeighbor::build(samples, cfg);
    REQUIRE(model.has_value());
    CHECK(model->evaluate(geom.x_at(cmid), geom.y_at(rmid))
          == Approx(direct).margin(1e-12));
}

TEST_CASE("T-044: natural neighbor preprocessing, batch, cancellation & export",
          "[t-044]") {
    auto samples = plane_samples();
    samples.push_back(P(std::numeric_limits<double>::infinity(), 0.0, 1.0));
    samples.push_back(samples[1]);
    NatNeighConfig cfg;
    JobContext job;
    auto model = NaturalNeighbor::build(samples, cfg, job);
    REQUIRE(model.has_value());
    CHECK(model->stats().dropped_nonfinite == 1);
    CHECK(model->stats().dropped_duplicates == 1);

    // Batch evaluate.
    std::vector<Point2D> q = {Point2D{1.0, 1.0}, Point2D{-5.0, 1.0}, Point2D{3.0, 2.5}};
    std::vector<double> out(q.size(), 0.0);
    auto r = model->evaluate(q, out, job);
    REQUIRE(r.has_value());
    CHECK(out[0] == Approx(plane(1.0, 1.0)).margin(1e-6));
    CHECK(out[1] == gs::core::kNoDataValue);
    CHECK(out[2] == Approx(plane(3.0, 2.5)).margin(1e-6));

    std::vector<double> short_out(1, 0.0);
    auto rs = model->evaluate(q, short_out, job);
    REQUIRE_FALSE(rs.has_value());
    CHECK(rs.error().code == ErrorCode::InvalidArgument);

    JobContext cancelled;
    cancelled.request_cancel();
    auto rc = model->evaluate(q, out, cancelled);
    REQUIRE_FALSE(rc.has_value());
    CHECK(rc.error().code == ErrorCode::Cancelled);

    // Errors: too few / collinear / invalid config.
    std::vector<PipelinePoint> few = {P(0, 0, 1), P(1, 1, 2)};
    auto bf = NaturalNeighbor::build(few, cfg);
    REQUIRE_FALSE(bf.has_value());
    CHECK(bf.error().code == ErrorCode::InvalidArgument);

    std::vector<PipelinePoint> col;
    for (int i = 0; i < 4; ++i) col.push_back(P(i, 2.0 * i, 1.0));
    auto bc = NaturalNeighbor::build(col, cfg);
    REQUIRE_FALSE(bc.has_value());
    CHECK(bc.error().code == ErrorCode::InvalidArgument);

    NatNeighConfig badcfg;
    badcfg.duplicate_tolerance = -2.0;
    auto bv = NaturalNeighbor::build(plane_samples(), badcfg);
    REQUIRE_FALSE(bv.has_value());
    CHECK(bv.error().code == ErrorCode::InvalidArgument);

    // Unbuilt model.
    NaturalNeighbor unbuilt;
    CHECK(unbuilt.evaluate(0.0, 0.0) == gs::core::kNoDataValue);
    CHECK_FALSE(unbuilt.contains(0.0, 0.0));
    auto ru = unbuilt.evaluate(q, out, job);
    REQUIRE_FALSE(ru.has_value());
    CHECK(ru.error().code == ErrorCode::InvalidArgument);

    // Mesh export delegates work for the natural neighbor mesh too.
    auto bln = model->to_bln();
    REQUIRE(bln.has_value());
    CHECK_FALSE(bln->empty());

    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "gs_t044_nn_export";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto shp = dir / "nn.shp";
    auto ws = model->export_shp(shp);
    REQUIRE(ws.has_value());
    CHECK(std::filesystem::exists(shp));
    CHECK(std::filesystem::exists(dir / "nn.shx"));
    CHECK(std::filesystem::exists(dir / "nn.dbf"));
    auto wb = model->export_bln(dir / "nn.bln");
    REQUIRE(wb.has_value());
    CHECK(std::filesystem::exists(dir / "nn.bln"));
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("T-044: natural neighbor is continuous across an interior edge", "[t-044]") {
    auto samples = plane_samples(6, 5.0);
    // give it a non-planar field to exercise the weights
    for (size_t i = 0; i < samples.size(); ++i) {
        samples[i].z = 2.0 * samples[i].x - 1.5 * samples[i].y
                     + 0.3 * samples[i].x * samples[i].y
                     + 0.2 * std::sin(double(i) * 1.7);
    }
    NatNeighConfig cfg;
    auto model = NaturalNeighbor::build(samples, cfg);
    REQUIRE(model.has_value());

    // Sample two sides of interior edges: values across tiny epsilon must agree.
    double max_jump = 0.0;
    for (const auto& t : model->triangles()) {
        const auto& a = model->points()[t.a];
        const auto& b = model->points()[t.b];
        const auto& c = model->points()[t.c];
        const double cx = (a.x + b.x + c.x) / 3.0;
        const double cy = (a.y + b.y + c.y) / 3.0;
        const double mx = 0.5 * (a.x + b.x), my = 0.5 * (a.y + b.y);
        // points slightly on either side of the segment midpoint toward centroid
        const double dx = cx - mx, dy = cy - my;
        const double len = std::hypot(dx, dy);
        if (len < 1e-9) continue;
        const double ux = dx / len, uy = dy / len;
        const double eps = 1e-6;
        const double z1 = model->evaluate(mx + eps * ux, my + eps * uy);
        const double z2 = model->evaluate(mx - eps * ux, my - eps * uy);
        if (gs::core::is_nodata(z1) || gs::core::is_nodata(z2)) continue;
        max_jump = std::max(max_jump, std::fabs(z1 - z2));
    }
    CHECK(max_jump < 1e-3);
}
