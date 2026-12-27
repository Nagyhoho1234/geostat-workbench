// =============================================================================
//  tests/unit/test_t-033.cpp — Gridding pipeline core (Task T-033)
//
//  Covers: preprocess (nonfinite/duplicates/bounds/log10/clamp), anisotropic
//  rotated-ellipse 1..32 sector KD search, fault barrier visibility graph,
//  breakline superseding, and convex-hull / alpha-shape / polygon masks.
// =============================================================================

#include "pipeline_core.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <vector>
#include <limits>
#include <span>

using Catch::Approx;
using namespace gs::gridding;
using gs::core::ErrorCode;
using gs::core::Grid2D;
using gs::core::GridGeometry;
using gs::core::JobContext;
using gs::core::Point2D;

namespace {

PipelinePoint pt(double x, double y, double z = 0.0) { return PipelinePoint{x, y, z}; }

// A vertical fault along x = 0 from y = -100 to y = 100.
ConstraintLine vertical_fault() {
    ConstraintLine c;
    c.vertices = {Point2D{0.0, -100.0}, Point2D{0.0, 100.0}};
    c.closed = false;
    c.is_fault = true;
    return c;
}

GridGeometry grid_geom(uint64_t rows, uint64_t cols,
                       double xmin, double xmax, double ymin, double ymax) {
    GridGeometry g;
    g.rows = rows;
    g.cols = cols;
    g.xmin = xmin;
    g.xmax = xmax;
    g.ymin = ymin;
    g.ymax = ymax;
    return g;
}

} // namespace

// =============================================================================
//  Preprocess
// =============================================================================
TEST_CASE("T-033 preprocess filters non-finite, duplicates and out-of-bounds",
          "[t033][preprocess]") {
    std::vector<PipelinePoint> in = {
        pt(0.0, 0.0, 1.0),
        pt(0.0, 0.0, 2.0),                // duplicate of #0
        pt(1.0, 1.0, 3.0),
        pt(std::nan(""), 1.0, 1.0),       // non-finite x
        pt(2.0, 2.0, std::numeric_limits<double>::infinity()),  // non-finite z
        pt(1e-12, 0.0, 4.0),              // near-duplicate of #0
        pt(100.0, 100.0, 5.0),            // outside bounds
    };
    PreprocessConfig cfg;
    cfg.remove_nonfinite = true;
    cfg.remove_duplicates = true;
    cfg.duplicate_tolerance = 1e-9;
    cfg.clip_to_bounds = true;
    cfg.bounds = BBox2D{0.0, 10.0, 0.0, 10.0};

    std::vector<PipelinePoint> out;
    auto stats = preprocess_points(in, cfg, out);
    REQUIRE(stats.has_value());
    CHECK(stats->input_count == 7);
    CHECK(stats->dropped_nonfinite == 2);
    CHECK(stats->dropped_duplicates == 2);
    CHECK(stats->dropped_outside == 1);
    REQUIRE(out.size() == 2);
    CHECK(stats->output_count == 2);
    // First occurrence kept.
    CHECK(out[0].x == Approx(0.0));
    CHECK(out[0].z == Approx(1.0));
    CHECK(out[1].x == Approx(1.0));
    CHECK(stats->z_input_min == Approx(1.0));
    CHECK(stats->z_input_max == Approx(5.0));
    CHECK(stats->z_output_min == Approx(1.0));
    CHECK(stats->z_output_max == Approx(3.0));
}

TEST_CASE("T-033 preprocess rejects invalid duplicate tolerance and bounds",
          "[t033][preprocess]") {
    std::vector<PipelinePoint> in = {pt(0, 0, 1)};
    std::vector<PipelinePoint> out;
    PreprocessConfig bad_tol;
    bad_tol.duplicate_tolerance = -1.0;
    auto r1 = preprocess_points(in, bad_tol, out);
    REQUIRE_FALSE(r1.has_value());
    CHECK(r1.error().code == ErrorCode::InvalidArgument);

    PreprocessConfig bad_bounds;
    bad_bounds.clip_to_bounds = true;
    bad_bounds.bounds = BBox2D{5.0, 1.0, 0.0, 1.0};
    auto r2 = preprocess_points(in, bad_bounds, out);
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().code == ErrorCode::InvalidArgument);

    PreprocessConfig bad_clamp;
    bad_clamp.clamp_z = true;
    bad_clamp.z_clamp_min = 10.0;
    bad_clamp.z_clamp_max = 1.0;
    auto r3 = preprocess_points(in, bad_clamp, out);
    REQUIRE_FALSE(r3.has_value());
}

TEST_CASE("T-033 log10 Z transform and clamp", "[t033][logz][clamp]") {
    std::vector<PipelinePoint> pts = {pt(0, 0, 1.0), pt(1, 0, 10.0), pt(2, 0, 100.0)};
    REQUIRE(apply_log10_z(pts).has_value());
    CHECK(pts[0].z == Approx(0.0));
    CHECK(pts[1].z == Approx(1.0));
    CHECK(pts[2].z == Approx(2.0));
    REQUIRE(apply_inverse_log10_z(pts).has_value());
    CHECK(pts[1].z == Approx(10.0));
    CHECK(pts[2].z == Approx(100.0));

    // z <= 0 rejected and input left untouched.
    std::vector<PipelinePoint> bad = {pt(0, 0, 1.0), pt(1, 0, 0.0)};
    auto r = apply_log10_z(bad);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);
    CHECK(bad[0].z == Approx(1.0));

    // Clamp points.
    std::vector<PipelinePoint> cp = {pt(0, 0, -5.0), pt(1, 0, 0.5), pt(2, 0, 9.0)};
    auto n = clamp_z_points(cp, 0.0, 1.0);
    REQUIRE(n.has_value());
    CHECK(*n == 2);
    CHECK(cp[0].z == Approx(0.0));
    CHECK(cp[1].z == Approx(0.5));
    CHECK(cp[2].z == Approx(1.0));

    auto bad_clamp = clamp_z_points(cp, 2.0, 1.0);
    REQUIRE_FALSE(bad_clamp.has_value());

    // Clamp grid skips NoData and refreshes extents.
    Grid2D grid;
    grid.geom = grid_geom(2, 2, 0, 1, 0, 1);
    grid.z = {-10.0, 0.5, 20.0, gs::core::kNoDataValue};
    auto gn = clamp_z_grid(grid, 0.0, 1.0);
    REQUIRE(gn.has_value());
    CHECK(*gn == 2);
    CHECK(grid.z[0] == Approx(0.0));
    CHECK(grid.z[2] == Approx(1.0));
    CHECK(gs::core::is_nodata(grid.z[3]));
    CHECK(grid.zmin == Approx(0.0));
    CHECK(grid.zmax == Approx(1.0));

    // Log10 combined with clamp in preprocess.
    std::vector<PipelinePoint> in = {pt(0, 0, 0.01), pt(1, 0, 1000.0)};
    PreprocessConfig cfg;
    cfg.apply_log10 = true;
    cfg.clamp_z = true;
    cfg.z_clamp_min = -1.0;
    cfg.z_clamp_max = 2.0;
    std::vector<PipelinePoint> out;
    auto st = preprocess_points(in, cfg, out);
    REQUIRE(st.has_value());
    CHECK(out[0].z == Approx(-1.0));
    CHECK(out[1].z == Approx(2.0));
    CHECK(st->clamped_count == 2);
}

// =============================================================================
//  Anisotropic rotated-ellipse sector search
// =============================================================================
TEST_CASE("T-033 ellipse sector index and rotation frame", "[t033][sector]") {
    // With a = b the ellipse is a circle: sectors are plain angular slices.
    CHECK(ellipse_sector_of(1.0, 0.0, 1.0, 1.0, 4) == 0);
    CHECK(ellipse_sector_of(0.0, 1.0, 1.0, 1.0, 4) == 1);
    CHECK(ellipse_sector_of(-1.0, 0.0, 1.0, 1.0, 4) == 2);
    CHECK(ellipse_sector_of(0.0, -1.0, 1.0, 1.0, 4) == 3);
    CHECK(ellipse_sector_of(1.0, 0.0, 1.0, 1.0, 1) == 0);

    // Anisotropy: the sector is decided in normalized ellipse coordinates.
    // Point (a, 0) is sector 0; point (0, b) is sector 1 for 4 sectors.
    CHECK(ellipse_sector_of(10.0, 0.0, 10.0, 1.0, 4) == 0);
    CHECK(ellipse_sector_of(0.0, 1.0, 10.0, 1.0, 4) == 1);

    // Rotation of 90 degrees moves the major axis from +x to +y.
    const double rot = std::numbers::pi / 2.0;
    const Point2D local = to_ellipse_local(Point2D{0.0, 5.0}, Point2D{0.0, 0.0}, rot);
    CHECK(local.x == Approx(5.0));
    CHECK(local.y == Approx(0.0).margin(1e-12));
    CHECK(ellipse_sector_of(local.x, local.y, 5.0, 1.0, 4) == 0);
}

TEST_CASE("T-033 KD index anisotropic rotated ellipse query", "[t033][sector][kdtree]") {
    // Points along a horizontal line (fits an ellipse elongated in x) and along
    // a vertical line (does not) — only the horizontal ones lie inside the
    // rotated ellipse.
    std::vector<PipelinePoint> pts = {
        pt(1.0, 0.0), pt(2.0, 0.0), pt(3.0, 0.0),   // on major axis
        pt(0.0, 1.0), pt(0.0, 2.0),                  // on minor axis (y)
        pt(0.0, 5.0),                                // outside minor extent
        pt(-2.0, 0.0),                               // negative x
    };
    auto idx = SpatialIndex2D::build(pts);
    REQUIRE(idx.has_value());
    CHECK(idx->size() == pts.size());

    EllipseSectorQuery q;
    q.center = Point2D{0.0, 0.0};
    q.semi_major = 3.5;
    q.semi_minor = 1.5;
    q.rotation_rad = 0.0;
    q.sectors = 4;
    q.max_neighbors = 16;
    q.max_normalized_distance = 1.0;

    auto hits = idx->query(q);
    REQUIRE(hits.has_value());
    // Expected: (1,0), (-2,0), (2,0), (3,0), (0,1). (0,2) and (0,5) outside.
    std::vector<double> xs;
    for (const NeighborHit& h : *hits) xs.push_back(pts[h.index].x);
    // Sorted by normalized distance: (1,0) nd=1/3.5, (0,1) nd=1/1.5, (2,0) 2/3.5,
    // (-2,0) 2/3.5, (3,0) 3/3.5.
    REQUIRE(hits->size() == 5);
    // Tightest normalized distances first: (1,0) 1/3.5, (-2,0) 2/3.5, (2,0) 2/3.5.
    CHECK(pts[hits->at(0).index].x == Approx(1.0));
    CHECK(hits->at(0).normalized_distance < hits->at(1).normalized_distance);
    CHECK(hits->at(3).normalized_distance == Approx(1.0 / 1.5));
    CHECK(hits->at(4).normalized_distance == Approx(3.0 / 3.5));
    for (const NeighborHit& h : *hits) CHECK(h.normalized_distance <= 1.0 + 1e-12);

    // The point (-2, 0) is in sector 2 (negative x), (0, 1) in sector 1.
    bool found_neg_sector2 = false;
    bool found_pos_sector0 = false;
    for (const NeighborHit& h : *hits) {
        if (pts[h.index].x == Approx(-2.0)) {
            CHECK(h.sector == 2);
            found_neg_sector2 = true;
        }
        if (pts[h.index].x == Approx(1.0)) {
            CHECK(h.sector == 0);
            found_pos_sector0 = true;
        }
    }
    CHECK(found_neg_sector2);
    CHECK(found_pos_sector0);

    // Rotate the ellipse by 90 degrees: now the vertical points (0,1),(0,2)
    // become the long-axis ones and (0,5) is still outside a=3.5.
    q.rotation_rad = std::numbers::pi / 2.0;
    auto rotated = idx->query(q);
    REQUIRE(rotated.has_value());
    bool has_y1 = false, has_y2 = false, has_y5 = false, has_x1 = false;
    for (const NeighborHit& h : *rotated) {
        const PipelinePoint& p = pts[h.index];
        if (p.y == Approx(1.0)) has_y1 = true;
        if (p.y == Approx(2.0)) has_y2 = true;
        if (p.y == Approx(5.0)) has_y5 = true;
        if (p.x == Approx(1.0)) has_x1 = true;
    }
    CHECK(has_y1);
    CHECK(has_y2);
    CHECK_FALSE(has_y5);
    CHECK(has_x1);  // x=1 lies within minor axis 1.5
}

TEST_CASE("T-033 sector partitioning covers 1..32 sectors and caps", "[t033][sector]") {
    // 64 points on a circle radius 10 around the origin.
    std::vector<PipelinePoint> pts;
    constexpr int kCount = 64;
    for (int i = 0; i < kCount; ++i) {
        const double a = 2.0 * std::numbers::pi * double(i) / double(kCount);
        pts.push_back(pt(10.0 * std::cos(a), 10.0 * std::sin(a)));
    }
    auto idx = SpatialIndex2D::build(pts);
    REQUIRE(idx.has_value());

    EllipseSectorQuery q;
    q.center = Point2D{0.0, 0.0};
    q.semi_major = 11.0;
    q.semi_minor = 11.0;
    q.max_normalized_distance = 1.0;
    q.max_neighbors = 128;

    // 1 sector: all 64 points land in sector 0.
    q.sectors = 1;
    auto one = idx->query(q);
    REQUIRE(one.has_value());
    CHECK(one->size() == kCount);
    for (const NeighborHit& h : *one) CHECK(h.sector == 0);

    // 4 sectors: 16 points per sector.
    q.sectors = 4;
    auto four = idx->query(q);
    REQUIRE(four.has_value());
    CHECK(four->size() == kCount);
    std::vector<int> per4(4, 0);
    for (const NeighborHit& h : *four) {
        REQUIRE(h.sector >= 0);
        REQUIRE(h.sector < 4);
        ++per4[static_cast<size_t>(h.sector)];
    }
    for (int s = 0; s < 4; ++s) CHECK(per4[static_cast<size_t>(s)] == kCount / 4);

    // 32 sectors: because a point sits exactly on a sector boundary, each
    // boundary point is counted in the sector that begins there, so counts are
    // 3 for even sectors and 1 for odd sectors (total 64, all sectors used).
    q.sectors = 32;
    auto thirtytwo = idx->query(q);
    REQUIRE(thirtytwo.has_value());
    CHECK(thirtytwo->size() == kCount);
    std::vector<int> per32(32, 0);
    for (const NeighborHit& h : *thirtytwo) {
        REQUIRE(h.sector >= 0);
        REQUIRE(h.sector < 32);
        ++per32[static_cast<size_t>(h.sector)];
    }
    int used32 = 0;
    for (int s = 0; s < 32; ++s) {
        CHECK(per32[static_cast<size_t>(s)] >= 1);
        CHECK(per32[static_cast<size_t>(s)] <= 3);
        if (per32[static_cast<size_t>(s)] > 0) ++used32;
    }
    CHECK(used32 == 32);

    // Per-sector cap: at most 1 point per sector.
    q.max_per_sector = 1;
    auto capped = idx->query(q);
    REQUIRE(capped.has_value());
    CHECK(capped->size() == 32);

    // Total cap.
    q.max_per_sector = 0;
    q.max_neighbors = 5;
    auto total = idx->query(q);
    REQUIRE(total.has_value());
    CHECK(total->size() == 5);

    // Out-of-range sector count is rejected.
    q.sectors = 33;
    auto bad = idx->query(q);
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidArgument);

    q.sectors = 0;
    CHECK_FALSE(idx->query(q).has_value());
}

TEST_CASE("T-033 KD radius query and validation", "[t033][sector][kdtree]") {
    std::vector<PipelinePoint> pts;
    for (int i = 0; i < 100; ++i) {
        pts.push_back(pt(double(i), 0.0));
    }
    auto idx = SpatialIndex2D::build(pts);
    REQUIRE(idx.has_value());
    auto r = idx->query_radius(Point2D{50.0, 0.0}, 2.0);
    REQUIRE(r.has_value());
    // Points 48,49,50,51,52.
    CHECK(r->size() == 5);
    for (size_t i : *r) CHECK(i >= 48);
    for (size_t i : *r) CHECK(i <= 52);

    // Invalid ellipse parameters.
    EllipseSectorQuery q;
    q.semi_major = 0.0;
    q.semi_minor = 1.0;
    auto bad = idx->query(q);
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidArgument);

    q.semi_major = 1.0;
    q.semi_minor = 2.0;  // minor > major
    CHECK_FALSE(idx->query(q).has_value());

    q.semi_minor = 1.0;
    q.max_neighbors = 0;
    CHECK_FALSE(idx->query(q).has_value());
}

// =============================================================================
//  Fault barriers, visibility graph, breakline superseding
// =============================================================================
TEST_CASE("T-033 fault barrier blocks cross-fault samples", "[t033][fault][visibility]") {
    // Samples left and right of the vertical fault at x = 0.
    std::vector<PipelinePoint> pts = {
        pt(-2.0, 0.0, 1.0), pt(-1.0, 0.0, 2.0),
        pt(1.0, 0.0, 3.0), pt(2.0, 0.0, 4.0),
    };
    std::vector<ConstraintLine> constraints = {vertical_fault()};

    // Segment crossing the fault is blocked.
    CHECK(crossed_by_fault(Point2D{-1.0, 0.0}, Point2D{1.0, 0.0}, constraints));
    CHECK(crossed_by_fault(Point2D{-2.0, 0.0}, Point2D{2.0, 0.0}, constraints));
    // Same side is never blocked.
    CHECK_FALSE(crossed_by_fault(Point2D{-2.0, 0.0}, Point2D{-1.0, 0.0}, constraints));
    CHECK_FALSE(crossed_by_fault(Point2D{1.0, 0.0}, Point2D{2.0, 0.0}, constraints));
    // Passing around the end of the fault (y > 100) is not blocked.
    CHECK_FALSE(crossed_by_fault(Point2D{-1.0, 101.0}, Point2D{1.0, 101.0}, constraints));

    auto graph = build_visibility_graph(pts, constraints);
    REQUIRE(graph.has_value());
    CHECK(graph->size() == 4);
    // Left pair connected, right pair connected, no cross-fault edges.
    CHECK(graph->visible(0, 1));
    CHECK(graph->visible(2, 3));
    CHECK_FALSE(graph->visible(0, 2));
    CHECK_FALSE(graph->visible(0, 3));
    CHECK_FALSE(graph->visible(1, 2));
    CHECK_FALSE(graph->visible(1, 3));
    CHECK(graph->visible(0, 0));  // self visible
    // Adjacency symmetric and no self loops stored.
    for (size_t i = 0; i < 4; ++i) {
        CHECK(graph->adj[i].size() == 1);
        CHECK(graph->adj[i][0] != i);
    }
    CHECK(graph->adj[0][0] == 1);
    CHECK(graph->adj[1][0] == 0);
    CHECK(graph->adj[2][0] == 3);
    CHECK(graph->adj[3][0] == 2);

    // max_edge_length filters out long edges within the same side.
    auto short_graph = build_visibility_graph(pts, constraints, 0.5);
    REQUIRE(short_graph.has_value());
    for (size_t i = 0; i < 4; ++i) CHECK(short_graph->adj[i].empty());
}

TEST_CASE("T-033 PipelineCore neighbors_of_source respects fault barrier",
          "[t033][fault][pipeline]") {
    std::vector<PipelinePoint> pts = {
        pt(-2.0, 0.0), pt(-1.0, 0.0), pt(-0.5, 0.0),
        pt(0.5, 0.0), pt(1.0, 0.0), pt(2.0, 0.0),
    };
    PipelineCore::BuildOptions opts;
    opts.constraints = {vertical_fault()};
    opts.build_visibility = true;

    PipelineCore core;
    JobContext job;
    auto r = core.build(pts, opts, job);
    REQUIRE(r.has_value());
    CHECK(core.points().size() == 6);

    EllipseSectorQuery q;
    q.semi_major = 3.0;
    q.semi_minor = 3.0;
    q.sectors = 8;
    q.max_neighbors = 10;
    q.max_normalized_distance = 1.0;

    // Source index 1 = (-1, 0) on the left side: all returned neighbors must be
    // left-side points, never the ones across the fault.
    auto nb = core.neighbors_of_source(1, q);
    REQUIRE(nb.has_value());
    REQUIRE_FALSE(nb->empty());
    for (const NeighborHit& h : *nb) {
        CHECK(core.points()[h.index].x < 0.0);
        CHECK(h.index != 1);
    }
    CHECK(nb->size() == 2);  // (-2,0) and (-0.5,0)

    // Without faults every other point is reachable.
    PipelineCore::BuildOptions no_fault_opts;
    no_fault_opts.constraints.clear();
    PipelineCore core2;
    auto r2 = core2.build(pts, no_fault_opts, job);
    REQUIRE(r2.has_value());
    auto nb2 = core2.neighbors_of_source(1, q);
    REQUIRE(nb2.has_value());
    CHECK(nb2->size() == 5);

    // Out-of-range source rejected.
    auto bad = core.neighbors_of_source(99, q);
    REQUIRE_FALSE(bad.has_value());

    // Unbuilt pipeline rejected.
    PipelineCore empty_core;
    auto unbuilt = empty_core.neighbors_of_source(0, q);
    REQUIRE_FALSE(unbuilt.has_value());
    CHECK(unbuilt.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("T-033 breaklines are traversable and supersede sample Z",
          "[t033][breakline]") {
    ConstraintLine breakline;
    breakline.vertices = {Point2D{0.0, -10.0}, Point2D{0.0, 10.0}};
    breakline.is_fault = false;
    breakline.priority = 1;
    breakline.z = 42.0;

    // A breakline does not block visibility.
    std::vector<PipelinePoint> pts = {pt(-1.0, 0.0, 1.0), pt(1.0, 0.0, 2.0)};
    std::vector<ConstraintLine> cons = {breakline};
    CHECK_FALSE(crossed_by_fault(Point2D{-1.0, 0.0}, Point2D{1.0, 0.0}, cons));
    auto graph = build_visibility_graph(pts, cons);
    REQUIRE(graph.has_value());
    CHECK(graph->visible(0, 1));

    // Nearest breakline Z within tolerance.
    auto hit = nearest_breakline_z(Point2D{0.2, 0.0}, cons, 1.0);
    REQUIRE(hit.has_value());
    CHECK(hit->z == Approx(42.0));
    CHECK(nearest_breakline_z(Point2D{5.0, 0.0}, cons, 1.0).has_value() == false);

    // Superseding: points within tolerance adopt the breakline Z.
    std::vector<PipelinePoint> samples = {
        pt(-0.5, 0.0, 1.0),  // near breakline -> superseded
        pt(0.4, 5.0, 2.0),   // near breakline -> superseded
        pt(5.0, 0.0, 3.0),   // far -> untouched
    };
    double max_change = 0.0;
    const size_t changed = supersede_points_by_breaklines(samples, cons, 1.0, &max_change);
    CHECK(changed == 2);
    CHECK(samples[0].z == Approx(42.0));
    CHECK(samples[1].z == Approx(42.0));
    CHECK(samples[2].z == Approx(3.0));
    CHECK(max_change == Approx(41.0));
}

TEST_CASE("T-033 higher-priority breakline supersedes lower; later wins ties",
          "[t033][breakline]") {
    ConstraintLine low;
    low.vertices = {Point2D{0.0, -1.0}, Point2D{10.0, -1.0}};  // horizontal at y=-1
    low.is_fault = false;
    low.priority = 1;
    low.z = 10.0;

    ConstraintLine high;
    high.vertices = {Point2D{0.0, 1.0}, Point2D{10.0, 1.0}};   // horizontal at y=+1
    high.is_fault = false;
    high.priority = 5;
    high.z = 99.0;

    std::vector<ConstraintLine> cons = {low, high};
    // Point (5, 0) is distance 1 from both lines: the higher priority wins.
    auto hit = nearest_breakline_z(Point2D{5.0, 0.0}, cons, 1.0);
    REQUIRE(hit.has_value());
    CHECK(hit->z == Approx(99.0));
    CHECK(hit->priority == 5);

    // Equal priority: the later line in the list wins.
    high.priority = 1;
    std::vector<ConstraintLine> tie = {low, high};
    auto tie_hit = nearest_breakline_z(Point2D{5.0, 0.0}, tie, 1.0);
    REQUIRE(tie_hit.has_value());
    CHECK(tie_hit->z == Approx(99.0));
    CHECK(tie_hit->line_index == 1);

    // Fault lines with z are never treated as breaklines.
    ConstraintLine fault_with_z = high;
    fault_with_z.is_fault = true;
    std::vector<ConstraintLine> only_fault = {fault_with_z};
    CHECK_FALSE(nearest_breakline_z(Point2D{5.0, 0.0}, only_fault, 1.0).has_value());
}

TEST_CASE("T-033 geometry helpers: segments_intersect and distance_to_polyline",
          "[t033][geometry]") {
    CHECK(segments_intersect(Point2D{0, 0}, Point2D{2, 2},
                             Point2D{0, 2}, Point2D{2, 0}));
    CHECK_FALSE(segments_intersect(Point2D{0, 0}, Point2D{1, 0},
                                   Point2D{0, 2}, Point2D{1, 2}));
    // Touching at a shared endpoint counts.
    CHECK(segments_intersect(Point2D{0, 0}, Point2D{1, 0},
                             Point2D{1, 0}, Point2D{2, 1}));

    ConstraintLine line;
    line.vertices = {Point2D{0, 0}, Point2D{10, 0}};
    CHECK(distance_to_polyline(Point2D{5, 3}, line) == Approx(3.0));
    CHECK(distance_to_polyline(Point2D{-3, 0}, line) == Approx(3.0));

    // Closed line adds the closing segment.
    ConstraintLine square;
    square.vertices = {Point2D{0, 0}, Point2D{4, 0}, Point2D{4, 4}, Point2D{0, 4}};
    square.closed = true;
    CHECK(distance_to_polyline(Point2D{-1, 2}, square) == Approx(1.0));
}

// =============================================================================
//  Convex hull / alpha shape / polygon masks
// =============================================================================
TEST_CASE("T-033 convex hull and point-in-polygon", "[t033][mask]") {
    std::vector<Point2D> pts = {
        Point2D{0, 0}, Point2D{4, 0}, Point2D{4, 4}, Point2D{0, 4},
        Point2D{2, 2},  // interior
    };
    const auto hull = convex_hull(pts);
    REQUIRE(hull.size() == 4);
    // CCW starting lexicographically smallest.
    CHECK(hull[0].x == Approx(0.0));
    CHECK(hull[0].y == Approx(0.0));
    // Interior point is inside; exterior is outside.
    CHECK(point_in_convex_polygon(Point2D{2, 2}, hull));
    CHECK_FALSE(point_in_convex_polygon(Point2D{5, 5}, hull));
    CHECK(point_in_polygon(Point2D{2, 2}, hull));
    CHECK_FALSE(point_in_polygon(Point2D{5, 5}, hull));
    // Boundary handling.
    CHECK(point_in_polygon(Point2D{0, 2}, hull, true));
    CHECK_FALSE(point_in_polygon(Point2D{0, 2}, hull, false));
    CHECK(point_in_convex_polygon(Point2D{4, 4}, hull, true));

    // Degenerate: collinear points produce no polygon.
    std::vector<Point2D> collinear = {Point2D{0, 0}, Point2D{1, 0}, Point2D{2, 0}};
    const auto bad_hull = convex_hull(collinear);
    CHECK(bad_hull.size() < 3);
}

TEST_CASE("T-033 polygon mask blanks outside nodes and keeps inside",
          "[t033][mask]") {
    // 5x5 grid on [0,4]x[0,4]; polygon is the central 2x2 square [1,3]x[1,3].
    GridGeometry geom = grid_geom(5, 5, 0.0, 4.0, 0.0, 4.0);
    MaskConfig cfg;
    cfg.mode = MaskMode::Polygon;
    cfg.polygons = {std::vector<Point2D>{Point2D{1, 1}, Point2D{3, 1},
                                         Point2D{3, 3}, Point2D{1, 3}}};
    auto mask = build_mask(geom, std::span<const Point2D>{}, cfg);
    REQUIRE(mask.has_value());
    REQUIRE(mask->size() == 25);
    // Nodes with x in {1,2,3} and y in {1,2,3} are inside: 9 nodes.
    size_t inside = 0;
    for (uint64_t r = 0; r < 5; ++r) {
        for (uint64_t c = 0; c < 5; ++c) {
            const bool expect = (c >= 1 && c <= 3 && r >= 1 && r <= 3);
            CHECK(((*mask)[static_cast<size_t>(r * 5 + c)] == 1) == expect);
            if (expect) ++inside;
        }
    }
    CHECK(inside == 9);

    // Apply mask to a grid.
    Grid2D grid;
    grid.geom = geom;
    grid.z.assign(25, 7.0);
    auto applied = apply_mask(grid, *mask);
    REQUIRE(applied.has_value());
    CHECK(grid.z[static_cast<size_t>(0)] == gs::core::kNoDataValue);  // corner blanked
    CHECK(grid.z[static_cast<size_t>(2 * 5 + 2)] == Approx(7.0));     // center kept
    CHECK(grid.nodata_count == 16);
    CHECK(grid.zmin == Approx(7.0));
    CHECK(grid.zmax == Approx(7.0));

    // Mismatched mask size rejected.
    std::vector<uint8_t> short_mask(4, 1);
    CHECK_FALSE(apply_mask(grid, short_mask).has_value());
}

TEST_CASE("T-033 convex-hull mask on a grid", "[t033][mask]") {
    GridGeometry geom = grid_geom(5, 5, 0.0, 4.0, 0.0, 4.0);
    std::vector<Point2D> pts = {Point2D{0, 0}, Point2D{4, 0},
                                Point2D{4, 4}, Point2D{0, 4}, Point2D{2, 2}};
    MaskConfig cfg;
    cfg.mode = MaskMode::ConvexHull;
    auto mask = build_mask(geom, pts, cfg);
    REQUIRE(mask.has_value());
    REQUIRE(mask->size() == 25);
    for (uint8_t v : *mask) CHECK(v == 1);  // square covers the whole grid
}

TEST_CASE("T-033 alpha-shape mask distinguishes dense region and gap",
          "[t033][mask][alpha]") {
    // Two 3x3 clusters: left cluster on x in [0,2], right cluster on
    // x in [8,10], both on y in [0,2]. Cell diagonal = sqrt(2) ~= 1.414.
    // A large alpha bridges the gap; a small alpha keeps the gap blank while
    // still covering the clusters.
    std::vector<Point2D> pts;
    for (double x : {0.0, 1.0, 2.0}) {
        for (double y : {0.0, 1.0, 2.0}) {
            pts.push_back(Point2D{x, y});
            pts.push_back(Point2D{x + 8.0, y});
        }
    }
    GridGeometry geom = grid_geom(11, 21, 0.0, 20.0, 0.0, 10.0);

    // Small alpha: cluster cells have circumradius ~0.707, so 0.9 covers them
    // and does not bridge the 6-unit gap between the clusters.
    const auto small = alpha_shape_mask(geom, pts, 0.9);
    REQUIRE(small.size() == geom.node_count());
    // Middle of the gap near x = 5 (col 5 columns at dx=1 -> x=5) should be blank.
    const uint64_t col_mid = 5;  // x = 5
    const uint64_t row_mid = 1;  // y = 1
    CHECK(small[static_cast<size_t>(row_mid * geom.cols + col_mid)] == 0);
    // Left cluster point (1,1) is inside.
    CHECK(small[static_cast<size_t>(1 * geom.cols + 1)] == 1);
    // Right cluster point (9,1) is inside.
    CHECK(small[static_cast<size_t>(1 * geom.cols + 9)] == 1);

    // Large alpha bridges the gap: the middle becomes covered.
    const auto large = alpha_shape_mask(geom, pts, 10.0);
    REQUIRE(large.size() == geom.node_count());
    CHECK(large[static_cast<size_t>(row_mid * geom.cols + col_mid)] == 1);

    // Non-positive alpha yields an all-zero mask.
    const auto none = alpha_shape_mask(geom, pts, 0.0);
    REQUIRE(none.size() == geom.node_count());
    for (uint8_t v : none) CHECK(v == 0);

    // Too few points yields an all-zero mask.
    std::vector<Point2D> two = {Point2D{0, 0}, Point2D{1, 1}};
    const auto tiny = alpha_shape_mask(geom, two, 1.0);
    for (uint8_t v : tiny) CHECK(v == 0);
}

TEST_CASE("T-033 build_mask None returns all ones", "[t033][mask]") {
    GridGeometry geom = grid_geom(3, 4, 0.0, 3.0, 0.0, 2.0);
    MaskConfig cfg;
    cfg.mode = MaskMode::None;
    auto mask = build_mask(geom, std::span<const Point2D>{}, cfg);
    REQUIRE(mask.has_value());
    REQUIRE(mask->size() == 12);
    for (uint8_t v : *mask) CHECK(v == 1);

    // Invalid geometry rejected.
    GridGeometry bad;
    bad.rows = 0;
    bad.cols = 0;
    CHECK_FALSE(build_mask(bad, std::span<const Point2D>{}, cfg).has_value());
}
