// =============================================================================
//  gs_geom/polygon_ops.cpp — Polygon Booleans (Union / Intersect / Difference),
//  Buffer (+/-) and Split / Combine Islands & Lakes (Task T-061, Ch. 28).
//
//  All planar overlay operations are delegated to GEOS (reentrant C API, one
//  context per call so concurrent calls are race-free). Results are converted
//  back to gs::geom::PolygonFeature rings with a fixed orientation convention:
//  shells CCW, holes CW, no repeated closing vertex.
// =============================================================================

#include "polygon_ops.hpp"

#include <geos_c.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <span>

namespace gs::geom {

using gs::core::ErrorCode;
using gs::core::Result;
using gs::core::Unexpected;

namespace {

template <typename T>
[[nodiscard]] Result<T> invalid(std::string message, std::string detail = {}) {
    return Result<T>(Unexpected<gs::core::Error>{
        gs::core::make_error(ErrorCode::InvalidArgument, std::move(message), std::move(detail))});
}

// =============================================================================
//  GEOS context / geometry RAII
// =============================================================================

class GeosContext {
public:
    GeosContext() : ctx_(GEOS_init_r()) {
        if (ctx_ != nullptr) {
            GEOSContext_setErrorMessageHandler_r(ctx_, &GeosContext::on_message, &message_);
        }
    }
    ~GeosContext() {
        if (ctx_ != nullptr) GEOS_finish_r(ctx_);
    }
    GeosContext(const GeosContext&) = delete;
    GeosContext& operator=(const GeosContext&) = delete;

    [[nodiscard]] GEOSContextHandle_t get() const noexcept { return ctx_; }
    [[nodiscard]] bool ok() const noexcept { return ctx_ != nullptr; }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }

private:
    static void on_message(const char* message, void* userdata) {
        auto* buffer = static_cast<std::string*>(userdata);
        if (buffer != nullptr) *buffer = message != nullptr ? message : "";
    }

    GEOSContextHandle_t ctx_{nullptr};
    std::string message_{};
};

// Owning handle to a GEOSGeometry (destroyed with its context).
class Geom {
public:
    Geom() = default;
    Geom(GEOSContextHandle_t ctx, GEOSGeometry* g) noexcept : ctx_(ctx), g_(g) {}
    ~Geom() {
        if (g_ != nullptr) GEOSGeom_destroy_r(ctx_, g_);
    }
    Geom(Geom&& other) noexcept : ctx_(other.ctx_), g_(std::exchange(other.g_, nullptr)) {}
    Geom& operator=(Geom&& other) noexcept {
        if (this != &other) {
            if (g_ != nullptr) GEOSGeom_destroy_r(ctx_, g_);
            ctx_ = other.ctx_;
            g_ = std::exchange(other.g_, nullptr);
        }
        return *this;
    }
    Geom(const Geom&) = delete;
    Geom& operator=(const Geom&) = delete;

    [[nodiscard]] explicit operator bool() const noexcept { return g_ != nullptr; }
    [[nodiscard]] GEOSGeometry* get() const noexcept { return g_; }
    [[nodiscard]] GEOSGeometry* release() noexcept { return std::exchange(g_, nullptr); }

private:
    GEOSContextHandle_t ctx_{nullptr};
    GEOSGeometry* g_{nullptr};
};

template <typename T>
[[nodiscard]] Result<T> geos_fail(const GeosContext& c, std::string what) {
    std::string detail = c.message().empty() ? std::string("GEOS operation failed") : c.message();
    if (detail.find("TopologyException") != std::string::npos) {
        what += " (topology error: the polygons are degenerate or self-intersecting even after "
                "automatic repair; simplify or fix the input geometry)";
    }
    return invalid<T>(std::move(what), detail);
}

// =============================================================================
//  Ring helpers
// =============================================================================

[[nodiscard]] bool validate_ring(const PolygonFeature& polygon, std::string& error) {
    if (polygon.vertices.size() < 3) {
        error = "polygon requires at least 3 vertices";
        return false;
    }
    for (const Vertex& v : polygon.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
            error = "polygon vertex is not finite";
            return false;
        }
    }
    return true;
}

[[nodiscard]] double ring_signed_area(const std::vector<Vertex>& v) noexcept {
    const std::size_t n = v.size();
    if (n < 3) return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vertex& a = v[i];
        const Vertex& b = v[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

void orient_ring(std::vector<Vertex>& v, bool ccw) {
    const double area = ring_signed_area(v);
    if ((ccw && area < 0.0) || (!ccw && area > 0.0)) {
        std::reverse(v.begin(), v.end());
    }
}

// Ring coordinates (closed by GEOS) -> open vertex list (no repeated end point).
[[nodiscard]] std::vector<Vertex> read_ring(GeosContext& c, const GEOSGeometry* ring) {
    std::vector<Vertex> out;
    if (ring == nullptr) return out;
    const GEOSCoordSequence* seq = GEOSGeom_getCoordSeq_r(c.get(), ring);
    if (seq == nullptr) return out;
    unsigned int size = 0;
    if (GEOSCoordSeq_getSize_r(c.get(), seq, &size) == 0) return out;
    out.reserve(size);
    for (unsigned int i = 0; i < size; ++i) {
        double x = 0.0;
        double y = 0.0;
        if (GEOSCoordSeq_getXY_r(c.get(), seq, i, &x, &y) == 0) return {};
        out.push_back(Vertex{x, y, 0.0});
    }
    if (out.size() >= 2 && out.front().x == out.back().x && out.front().y == out.back().y) {
        out.pop_back();
    }
    return out;
}

// =============================================================================
//  PolygonFeature / ComplexPolygon -> GEOS
// =============================================================================

[[nodiscard]] GEOSGeometry* make_ring(GeosContext& c, const PolygonFeature& ring) {
    const std::size_t n = ring.vertices.size();
    if (n < 3) return nullptr;
    GEOSCoordSequence* seq =
        GEOSCoordSeq_create_r(c.get(), static_cast<unsigned int>(n + 1), 2);
    if (seq == nullptr) return nullptr;
    for (std::size_t i = 0; i < n; ++i) {
        if (GEOSCoordSeq_setXY_r(c.get(), seq, static_cast<unsigned int>(i),
                                 ring.vertices[i].x, ring.vertices[i].y) == 0) {
            GEOSCoordSeq_destroy_r(c.get(), seq);
            return nullptr;
        }
    }
    const Vertex& first = ring.vertices[0];
    if (GEOSCoordSeq_setXY_r(c.get(), seq, static_cast<unsigned int>(n), first.x, first.y) == 0) {
        GEOSCoordSeq_destroy_r(c.get(), seq);
        return nullptr;
    }
    GEOSGeometry* linear_ring = GEOSGeom_createLinearRing_r(c.get(), seq);
    if (linear_ring == nullptr) GEOSCoordSeq_destroy_r(c.get(), seq);
    return linear_ring;
}

// Builds a GEOS polygon from shell + optional holes (empty vector == no holes).
[[nodiscard]] Geom make_polygon_geom(GeosContext& c, const PolygonFeature& shell,
                                     const std::vector<PolygonFeature>* holes) {
    Geom shell_ring(c.get(), make_ring(c, shell));
    if (!shell_ring) return Geom(c.get(), nullptr);

    std::vector<Geom> hole_rings;
    if (holes != nullptr) {
        hole_rings.reserve(holes->size());
        for (const PolygonFeature& hole : *holes) {
            Geom hr(c.get(), make_ring(c, hole));
            if (!hr) return Geom(c.get(), nullptr);
            hole_rings.push_back(std::move(hr));
        }
    }

    std::vector<GEOSGeometry*> raw_holes;
    raw_holes.reserve(hole_rings.size());
    for (Geom& h : hole_rings) raw_holes.push_back(h.get());

    GEOSGeometry* poly = GEOSGeom_createPolygon_r(
        c.get(), shell_ring.get(), raw_holes.empty() ? nullptr : raw_holes.data(),
        static_cast<unsigned int>(raw_holes.size()));
    if (poly != nullptr) {
        (void)shell_ring.release();
        for (Geom& h : hole_rings) (void)h.release();
    }
    return Geom(c.get(), poly);
}

[[nodiscard]] Geom make_polygon_geom(GeosContext& c, const ComplexPolygon& complex) {
    return make_polygon_geom(c, complex.shell, &complex.holes);
}

// Collection from owning handles; ownership of the parts transfers on success.
[[nodiscard]] Geom make_collection(GeosContext& c, int type, std::vector<Geom>& parts) {
    std::vector<GEOSGeometry*> raw;
    raw.reserve(parts.size());
    for (Geom& p : parts) raw.push_back(p.get());
    if (raw.empty()) return Geom(c.get(), GEOSGeom_createEmptyCollection_r(c.get(), type));
    GEOSGeometry* coll = GEOSGeom_createCollection_r(
        c.get(), type, raw.data(), static_cast<unsigned int>(raw.size()));
    if (coll != nullptr) {
        for (Geom& p : parts) (void)p.release();
    }
    return Geom(c.get(), coll);
}

// Extracts the polygonal parts of `g` (Polygon / MultiPolygon / nested
// collections) into a MultiPolygon; lines and points produced by MakeValid
// are dropped. Returns an empty Geom when no polygonal part exists.
[[nodiscard]] Geom polygonal_part(GeosContext& c, const GEOSGeometry* g) {
    const int type = GEOSGeomTypeId_r(c.get(), g);
    if (type == GEOS_POLYGON || type == GEOS_MULTIPOLYGON) {
        return Geom(c.get(), GEOSGeom_clone_r(c.get(), g));
    }
    if (type != GEOS_GEOMETRYCOLLECTION) return Geom{};
    std::vector<Geom> polys;
    const int count = GEOSGetNumGeometries_r(c.get(), g);
    for (int i = 0; i < count; ++i) {
        const GEOSGeometry* child = GEOSGetGeometryN_r(c.get(), g, i);
        if (child == nullptr) continue;
        const int ct = GEOSGeomTypeId_r(c.get(), child);
        if (ct == GEOS_POLYGON) {
            Geom clone(c.get(), GEOSGeom_clone_r(c.get(), child));
            if (clone) polys.push_back(std::move(clone));
        } else if (ct == GEOS_MULTIPOLYGON || ct == GEOS_GEOMETRYCOLLECTION) {
            Geom sub = polygonal_part(c, child);
            if (!sub) continue;
            const int sn = GEOSGetNumGeometries_r(c.get(), sub.get());
            for (int k = 0; k < sn; ++k) {
                Geom clone(c.get(), GEOSGeom_clone_r(c.get(), GEOSGetGeometryN_r(c.get(), sub.get(), k)));
                if (clone) polys.push_back(std::move(clone));
            }
        }
    }
    if (polys.empty()) return Geom{};
    std::vector<GEOSGeometry*> raw;
    raw.reserve(polys.size());
    for (Geom& p : polys) raw.push_back(p.get());
    GEOSGeometry* multi = GEOSGeom_createCollection_r(c.get(), GEOS_MULTIPOLYGON, raw.data(),
                                                      static_cast<unsigned int>(raw.size()));
    if (multi != nullptr) {
        for (Geom& p : polys) (void)p.release();  // ownership moved into the collection
    }
    return Geom(c.get(), multi);
}

// Invalid input (self-intersecting "bow-tie" rings, overlapping holes, ...)
// makes GEOS overlays throw TopologyException or return garbage. Repair such
// geometries up front: GEOSMakeValid (GEOS >= 3.8), falling back to
// buffer(0). Returns the repaired geometry, or an empty Geom with `error` set.
[[nodiscard]] Geom repair_if_invalid(GeosContext& c, Geom g, std::string& error) {
    if (!g) return g;
    if (GEOSisValid_r(c.get(), g.get()) == 1) return g;
    const std::string reason = c.message();
    Geom fixed;
#if GEOS_VERSION_MAJOR > 3 || (GEOS_VERSION_MAJOR == 3 && GEOS_VERSION_MINOR >= 8)
    {
        Geom made(c.get(), GEOSMakeValid_r(c.get(), g.get()));
        if (made) fixed = polygonal_part(c, made.get());
    }
#endif
    if (!fixed || GEOSisValid_r(c.get(), fixed.get()) != 1) {
        Geom buffered(c.get(), GEOSBuffer_r(c.get(), g.get(), 0.0, 8));
        if (buffered) fixed = polygonal_part(c, buffered.get());
    }
    if (!fixed || GEOSisEmpty_r(c.get(), fixed.get()) == 1) {
        error = "invalid polygon could not be repaired (MakeValid / buffer(0) produced no area)";
        if (!reason.empty()) error += ": " + reason;
        return Geom{};
    }
    return fixed;
}

[[nodiscard]] std::vector<Geom> build_polygon_geoms(GeosContext& c,
                                                    std::span<const PolygonFeature> polygons,
                                                    std::string& error) {
    std::vector<Geom> parts;
    parts.reserve(polygons.size());
    for (const PolygonFeature& p : polygons) {
        if (!validate_ring(p, error)) return {};
        Geom g = make_polygon_geom(c, p, nullptr);
        if (!g) {
            error = c.message().empty() ? "failed to construct GEOS polygon" : c.message();
            parts.clear();
            return {};
        }
        g = repair_if_invalid(c, std::move(g), error);
        if (!g) {
            parts.clear();
            return {};
        }
        parts.push_back(std::move(g));
    }
    return parts;
}

// =============================================================================
//  GEOS -> PolygonSet
// =============================================================================

[[nodiscard]] bool read_polygon(GeosContext& c, const GEOSGeometry* poly, ComplexPolygon& out) {
    const GEOSGeometry* exterior = GEOSGetExteriorRing_r(c.get(), poly);
    if (exterior == nullptr) return false;

    PolygonFeature shell;
    shell.vertices = read_ring(c, exterior);
    if (shell.vertices.size() < 3) return false;
    orient_ring(shell.vertices, /*ccw=*/true);
    shell.has_z = false;
    shell.id = "Polygon";
    out.shell = std::move(shell);
    out.holes.clear();

    const int hole_count = GEOSGetNumInteriorRings_r(c.get(), poly);
    for (int i = 0; i < hole_count; ++i) {
        const GEOSGeometry* hole_ring = GEOSGetInteriorRingN_r(c.get(), poly, i);
        PolygonFeature hole;
        hole.vertices = read_ring(c, hole_ring);
        if (hole.vertices.size() < 3) continue;
        orient_ring(hole.vertices, /*ccw=*/false);
        hole.has_z = false;
        hole.id = "Polygon";
        out.holes.push_back(std::move(hole));
    }
    return true;
}

void read_geometry(GeosContext& c, const GEOSGeometry* g, PolygonSet& out) {
    if (g == nullptr) return;
    if (GEOSisEmpty_r(c.get(), g) == 1) return;
    const int type = GEOSGeomTypeId_r(c.get(), g);
    if (type == GEOS_POLYGON) {
        ComplexPolygon cp;
        if (read_polygon(c, g, cp)) out.polygons.push_back(std::move(cp));
        return;
    }
    if (type == GEOS_MULTIPOLYGON || type == GEOS_GEOMETRYCOLLECTION) {
        const int count = GEOSGetNumGeometries_r(c.get(), g);
        for (int i = 0; i < count; ++i) {
            const GEOSGeometry* child = GEOSGetGeometryN_r(c.get(), g, i);
            if (child != nullptr) read_geometry(c, child, out);
        }
    }
    // Points / linestrings (zero-area results of touching operations) carry no
    // polygon and are ignored.
}

// =============================================================================
//  Buffer helpers
// =============================================================================

[[nodiscard]] int geos_cap(BufferCapStyle style) noexcept {
    switch (style) {
        case BufferCapStyle::Flat: return GEOSBUF_CAP_FLAT;
        case BufferCapStyle::Square: return GEOSBUF_CAP_SQUARE;
        case BufferCapStyle::Round: break;
    }
    return GEOSBUF_CAP_ROUND;
}

[[nodiscard]] int geos_join(BufferJoinStyle style) noexcept {
    switch (style) {
        case BufferJoinStyle::Mitre: return GEOSBUF_JOIN_MITRE;
        case BufferJoinStyle::Bevel: return GEOSBUF_JOIN_BEVEL;
        case BufferJoinStyle::Round: break;
    }
    return GEOSBUF_JOIN_ROUND;
}

[[nodiscard]] Result<void> validate_buffer_options(const BufferOptions& options) {
    if (!std::isfinite(options.distance)) {
        return invalid<void>("buffer distance must be finite");
    }
    if (options.buffer_count < 1) {
        return invalid<void>("buffer count must be at least 1");
    }
    if (options.quadrant_segments < 1) {
        return invalid<void>("quadrant segments must be at least 1");
    }
    if (!std::isfinite(options.mitre_limit) || options.mitre_limit <= 0.0) {
        return invalid<void>("mitre limit must be finite and positive");
    }
    return gs::core::ok_result();
}

[[nodiscard]] Geom geos_buffer(GeosContext& c, const GEOSGeometry* g, const BufferOptions& options) {
    return Geom(c.get(),
                GEOSBufferWithStyle_r(c.get(), g, options.distance, options.quadrant_segments,
                                      geos_cap(options.cap_style), geos_join(options.join_style),
                                      options.mitre_limit));
}

// Runs `options.buffer_count` concentric buffers starting from `start`.
// Each ring is built from the previous ring polygon (Ch. 28 "Number of
// Buffers": subsequent buffers are at the distance from the previous buffer
// polygon). Stops when a ring collapses to empty.
[[nodiscard]] Result<BufferResult> buffer_rings_from(GeosContext& c, Geom start,
                                                     const BufferOptions& options) {
    BufferResult result;
    result.buffer_count = options.buffer_count;
    result.distance = options.distance;

    Geom current = std::move(start);
    for (int k = 0; k < options.buffer_count; ++k) {
        Geom next = geos_buffer(c, current.get(), options);
        if (!next) return geos_fail<BufferResult>(c, "buffer operation failed");

        PolygonSet step;
        read_geometry(c, next.get(), step);
        if (!options.keep_holes) {
            for (ComplexPolygon& cp : step.polygons) cp.holes.clear();
        }
        if (step.empty()) break;

        for (ComplexPolygon& cp : step.polygons) result.polygons.push_back(std::move(cp));
        current = std::move(next);
    }
    return result;
}

// =============================================================================
//  Difference helpers
// =============================================================================

[[nodiscard]] Result<PolygonSet> finite_polygon_set(std::string error) {
    return invalid<PolygonSet>("invalid polygon", std::move(error));
}

}  // namespace

// =============================================================================
//  ComplexPolygon / PolygonSet aggregates
// =============================================================================

double ComplexPolygon::area() const noexcept {
    if (empty()) return 0.0;
    double a = shell.area();
    for (const PolygonFeature& hole : holes) a -= hole.area();
    return a < 0.0 ? 0.0 : a;
}

std::size_t PolygonSet::hole_count() const noexcept {
    std::size_t n = 0;
    for (const ComplexPolygon& cp : polygons) n += cp.holes.size();
    return n;
}

double PolygonSet::area() const noexcept {
    double a = 0.0;
    for (const ComplexPolygon& cp : polygons) a += cp.area();
    return a;
}

double BufferResult::area() const noexcept {
    double a = 0.0;
    for (const ComplexPolygon& cp : polygons) a += cp.area();
    return a;
}

// =============================================================================
//  Union / Intersect / Difference
// =============================================================================

Result<PolygonSet> union_polygons(std::span<const PolygonFeature> polygons) {
    if (polygons.empty()) return PolygonSet{};

    GeosContext c;
    if (!c.ok()) return invalid<PolygonSet>("GEOS context could not be initialised");

    std::string error;
    std::vector<Geom> parts = build_polygon_geoms(c, polygons, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));

    Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, parts);
    if (!collection) return geos_fail<PolygonSet>(c, "failed to build polygon collection");

    Geom merged(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
    if (!merged) return geos_fail<PolygonSet>(c, "union operation failed");

    PolygonSet out;
    read_geometry(c, merged.get(), out);
    return out;
}

Result<PolygonSet> intersect_polygons(std::span<const PolygonFeature> polygons) {
    if (polygons.size() < 2) {
        return invalid<PolygonSet>("intersect requires at least two polygons");
    }

    GeosContext c;
    if (!c.ok()) return invalid<PolygonSet>("GEOS context could not be initialised");

    std::string error;
    std::vector<Geom> parts = build_polygon_geoms(c, polygons, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));

    Geom acc = std::move(parts[0]);
    for (std::size_t i = 1; i < parts.size(); ++i) {
        Geom next(c.get(), GEOSIntersection_r(c.get(), acc.get(), parts[i].get()));
        if (!next) return geos_fail<PolygonSet>(c, "intersection operation failed");
        acc = std::move(next);
        if (GEOSisEmpty_r(c.get(), acc.get()) == 1) return PolygonSet{};
    }

    PolygonSet out;
    read_geometry(c, acc.get(), out);
    return out;
}

Result<PolygonSet> difference_polygons(std::span<const PolygonFeature> polygons) {
    if (polygons.size() < 2) {
        return invalid<PolygonSet>("difference requires at least two polygons");
    }

    GeosContext c;
    if (!c.ok()) return invalid<PolygonSet>("GEOS context could not be initialised");

    std::string error;
    std::vector<Geom> parts = build_polygon_geoms(c, polygons, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));

    // Ch. 28 "Difference of Polygons": new polygons that do not contain
    // overlapping portions of the selection. Each selected polygon loses the
    // portions overlapped by any of the others; the surviving pieces are
    // returned together (for two polygons this is the symmetric difference).
    std::vector<Geom> pieces;
    pieces.reserve(parts.size());

    for (std::size_t i = 0; i < parts.size(); ++i) {
        Geom others;
        if (parts.size() == 2) {
            others = Geom(c.get(), GEOSGeom_clone_r(c.get(), parts[1 - i].get()));
        } else {
            std::vector<Geom> clones;
            clones.reserve(parts.size() - 1);
            for (std::size_t j = 0; j < parts.size(); ++j) {
                if (j == i) continue;
                Geom clone(c.get(), GEOSGeom_clone_r(c.get(), parts[j].get()));
                if (!clone) return geos_fail<PolygonSet>(c, "difference operation failed");
                clones.push_back(std::move(clone));
            }
            Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, clones);
            if (!collection) return geos_fail<PolygonSet>(c, "difference operation failed");
            others = Geom(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
        }
        if (!others) return geos_fail<PolygonSet>(c, "difference operation failed");

        Geom diff(c.get(), GEOSDifference_r(c.get(), parts[i].get(), others.get()));
        if (!diff) return geos_fail<PolygonSet>(c, "difference operation failed");
        if (GEOSisEmpty_r(c.get(), diff.get()) != 1) pieces.push_back(std::move(diff));
    }

    if (pieces.empty()) return PolygonSet{};

    Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, pieces);
    if (!collection) return geos_fail<PolygonSet>(c, "difference operation failed");

    Geom merged(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
    if (!merged) return geos_fail<PolygonSet>(c, "difference operation failed");

    PolygonSet out;
    read_geometry(c, merged.get(), out);
    return out;
}

Result<PolygonSet> boolean_op(BoolOp op, const PolygonSet& a, const PolygonSet& b) {
    auto build_geoms = [](GeosContext& c, const PolygonSet& set, std::string& error) {
        std::vector<Geom> geoms;
        geoms.reserve(set.polygons.size());
        for (const ComplexPolygon& cp : set.polygons) {
            if (cp.empty()) continue;
            if (!validate_ring(cp.shell, error)) return std::vector<Geom>{};
            for (const PolygonFeature& hole : cp.holes) {
                if (!validate_ring(hole, error)) return std::vector<Geom>{};
            }
            Geom g = make_polygon_geom(c, cp);
            if (!g) {
                error = c.message().empty() ? "failed to construct GEOS polygon" : c.message();
                return std::vector<Geom>{};
            }
            g = repair_if_invalid(c, std::move(g), error);
            if (!g) return std::vector<Geom>{};
            geoms.push_back(std::move(g));
        }
        return geoms;
    };

    GeosContext c;
    if (!c.ok()) return invalid<PolygonSet>("GEOS context could not be initialised");

    std::string error;
    std::vector<Geom> parts_a = build_geoms(c, a, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));
    std::vector<Geom> parts_b = build_geoms(c, b, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));

    auto to_union = [&c](std::vector<Geom>& parts) -> Result<Geom> {
        if (parts.empty()) return invalid<Geom>("empty set");
        Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, parts);
        if (!collection) return Result<Geom>(Unexpected<gs::core::Error>{
            gs::core::make_error(ErrorCode::InvalidArgument, "failed to build polygon collection")});
        Geom merged(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
        if (!merged) {
            return Result<Geom>(Unexpected<gs::core::Error>{
                gs::core::make_error(ErrorCode::InvalidArgument, "union operation failed")});
        }
        return merged;
    };

    // Handle empty operands directly (GEOS cannot union an empty collection).
    if (parts_a.empty() && parts_b.empty()) return PolygonSet{};
    if (parts_a.empty()) {
        if (op == BoolOp::Union) {
            auto merged = to_union(parts_b);
            if (!merged) return invalid<PolygonSet>(merged.error().message);
            PolygonSet out;
            read_geometry(c, merged->get(), out);
            return out;
        }
        return PolygonSet{};
    }
    if (parts_b.empty()) {
        if (op == BoolOp::Union || op == BoolOp::Difference) {
            auto merged = to_union(parts_a);
            if (!merged) return invalid<PolygonSet>(merged.error().message);
            PolygonSet out;
            read_geometry(c, merged->get(), out);
            return out;
        }
        return PolygonSet{};
    }

    auto merged_a = to_union(parts_a);
    if (!merged_a) return invalid<PolygonSet>(merged_a.error().message);
    auto merged_b = to_union(parts_b);
    if (!merged_b) return invalid<PolygonSet>(merged_b.error().message);

    Geom result;
    switch (op) {
        case BoolOp::Union:
            result = Geom(c.get(), GEOSUnion_r(c.get(), merged_a->get(), merged_b->get()));
            break;
        case BoolOp::Intersect:
            result = Geom(c.get(), GEOSIntersection_r(c.get(), merged_a->get(), merged_b->get()));
            break;
        case BoolOp::Difference:
            result = Geom(c.get(), GEOSDifference_r(c.get(), merged_a->get(), merged_b->get()));
            break;
    }
    if (!result) return geos_fail<PolygonSet>(c, "boolean operation failed");

    PolygonSet out;
    read_geometry(c, result.get(), out);
    return out;
}

namespace {

[[nodiscard]] PolygonSet single_polygon_set(const PolygonFeature& p) {
    PolygonSet set;
    ComplexPolygon cp;
    cp.shell = p;
    set.polygons.push_back(std::move(cp));
    return set;
}

}  // namespace

Result<PolygonSet> polygon_union(const PolygonFeature& a, const PolygonFeature& b) {
    return boolean_op(BoolOp::Union, single_polygon_set(a), single_polygon_set(b));
}

Result<PolygonSet> polygon_intersect(const PolygonFeature& a, const PolygonFeature& b) {
    return boolean_op(BoolOp::Intersect, single_polygon_set(a), single_polygon_set(b));
}

Result<PolygonSet> polygon_difference(const PolygonFeature& a, const PolygonFeature& b) {
    return boolean_op(BoolOp::Difference, single_polygon_set(a), single_polygon_set(b));
}

// =============================================================================
//  Buffer
// =============================================================================

Result<ComplexPolygon> buffer_polygon(const PolygonFeature& polygon, double distance,
                                      int quadrant_segments) {
    BufferOptions options;
    options.distance = distance;
    options.buffer_count = 1;
    options.quadrant_segments = quadrant_segments;
    auto result = buffer_polygon_rings(polygon, options);
    if (!result) return Result<ComplexPolygon>(Unexpected<gs::core::Error>{result.error()});
    if (result->polygons.empty()) return ComplexPolygon{};
    return result->polygons.front();
}

Result<BufferResult> buffer_polygon(const PolygonFeature& polygon, const BufferOptions& options) {
    return buffer_polygon_rings(polygon, options);
}

Result<BufferResult> buffer_polygon(const ComplexPolygon& polygon, const BufferOptions& options) {
    auto valid = validate_buffer_options(options);
    if (!valid) return Result<BufferResult>(Unexpected<gs::core::Error>{valid.error()});
    std::string error;
    if (!validate_ring(polygon.shell, error)) {
        return invalid<BufferResult>("invalid polygon", std::move(error));
    }
    for (const PolygonFeature& hole : polygon.holes) {
        if (!validate_ring(hole, error)) {
            return invalid<BufferResult>("invalid hole", std::move(error));
        }
    }

    GeosContext c;
    if (!c.ok()) return invalid<BufferResult>("GEOS context could not be initialised");

    Geom start = make_polygon_geom(c, polygon);
    if (!start) return geos_fail<BufferResult>(c, "failed to construct GEOS polygon");
    std::string repair_error;
    start = repair_if_invalid(c, std::move(start), repair_error);
    if (!start) return invalid<BufferResult>("invalid polygon", repair_error);
    return buffer_rings_from(c, std::move(start), options);
}

Result<BufferResult> buffer_polygon_rings(const PolygonFeature& polygon,
                                          const BufferOptions& options) {
    auto valid = validate_buffer_options(options);
    if (!valid) return Result<BufferResult>(Unexpected<gs::core::Error>{valid.error()});
    std::string error;
    if (!validate_ring(polygon, error)) {
        return invalid<BufferResult>("invalid polygon", std::move(error));
    }

    GeosContext c;
    if (!c.ok()) return invalid<BufferResult>("GEOS context could not be initialised");

    Geom start = make_polygon_geom(c, polygon, nullptr);
    if (!start) return geos_fail<BufferResult>(c, "failed to construct GEOS polygon");
    std::string repair_error;
    start = repair_if_invalid(c, std::move(start), repair_error);
    if (!start) return invalid<BufferResult>("invalid polygon", repair_error);
    return buffer_rings_from(c, std::move(start), options);
}

Result<BufferResult> buffer_point(gs::core::Point2D point, const BufferOptions& options) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        return invalid<BufferResult>("point coordinates must be finite");
    }
    auto valid = validate_buffer_options(options);
    if (!valid) return Result<BufferResult>(Unexpected<gs::core::Error>{valid.error()});
    if (options.distance <= 0.0) {
        return invalid<BufferResult>("buffer distance must be positive for a point");
    }

    GeosContext c;
    if (!c.ok()) return invalid<BufferResult>("GEOS context could not be initialised");

    Geom start(c.get(), GEOSGeom_createPointFromXY_r(c.get(), point.x, point.y));
    if (!start) return geos_fail<BufferResult>(c, "failed to construct GEOS point");
    return buffer_rings_from(c, std::move(start), options);
}

Result<BufferResult> buffer_polyline(const PolylineFeature& polyline,
                                     const BufferOptions& options) {
    auto valid = validate_buffer_options(options);
    if (!valid) return Result<BufferResult>(Unexpected<gs::core::Error>{valid.error()});
    if (polyline.vertices.size() < 2) {
        return invalid<BufferResult>("polyline requires at least 2 vertices");
    }
    for (const Vertex& v : polyline.vertices) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) {
            return invalid<BufferResult>("polyline vertex is not finite");
        }
    }

    // Ch. 28: a negative buffer polygon is not created for polylines.
    if (options.distance <= 0.0) {
        BufferResult empty;
        empty.buffer_count = options.buffer_count;
        empty.distance = options.distance;
        return empty;
    }

    GeosContext c;
    if (!c.ok()) return invalid<BufferResult>("GEOS context could not be initialised");

    const std::size_t n = polyline.vertices.size();
    GEOSCoordSequence* seq = GEOSCoordSeq_create_r(c.get(), static_cast<unsigned int>(n), 2);
    if (seq == nullptr) return geos_fail<BufferResult>(c, "failed to create coordinate sequence");
    for (std::size_t i = 0; i < n; ++i) {
        if (GEOSCoordSeq_setXY_r(c.get(), seq, static_cast<unsigned int>(i),
                                 polyline.vertices[i].x, polyline.vertices[i].y) == 0) {
            GEOSCoordSeq_destroy_r(c.get(), seq);
            return geos_fail<BufferResult>(c, "failed to fill coordinate sequence");
        }
    }
    Geom start(c.get(), GEOSGeom_createLineString_r(c.get(), seq));
    if (!start) {
        GEOSCoordSeq_destroy_r(c.get(), seq);
        return geos_fail<BufferResult>(c, "failed to construct GEOS linestring");
    }
    return buffer_rings_from(c, std::move(start), options);
}

Result<BufferResult> buffer_polygons(std::span<const PolygonFeature> polygons,
                                     const BufferOptions& options) {
    auto valid = validate_buffer_options(options);
    if (!valid) return Result<BufferResult>(Unexpected<gs::core::Error>{valid.error()});

    BufferResult result;
    result.buffer_count = options.buffer_count;
    result.distance = options.distance;
    if (polygons.empty()) return result;

    if (!options.combine_overlapping) {
        for (const PolygonFeature& polygon : polygons) {
            auto rings = buffer_polygon_rings(polygon, options);
            if (!rings) return rings;
            for (ComplexPolygon& cp : rings->polygons) {
                result.polygons.push_back(std::move(cp));
            }
        }
        return result;
    }

    // Combine overlapping buffer polygons as with Union Polygons.
    GeosContext c;
    if (!c.ok()) return invalid<BufferResult>("GEOS context could not be initialised");

    std::vector<Geom> buffer_geoms;
    for (const PolygonFeature& polygon : polygons) {
        auto rings = buffer_polygon_rings(polygon, options);
        if (!rings) return rings;
        for (const ComplexPolygon& cp : rings->polygons) {
            Geom g = make_polygon_geom(c, cp);
            if (!g) return geos_fail<BufferResult>(c, "failed to construct buffer polygon");
            buffer_geoms.push_back(std::move(g));
        }
    }
    if (buffer_geoms.empty()) return result;

    Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, buffer_geoms);
    if (!collection) return geos_fail<BufferResult>(c, "failed to build buffer collection");
    Geom merged(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
    if (!merged) return geos_fail<BufferResult>(c, "buffer combine (union) failed");

    PolygonSet combined;
    read_geometry(c, merged.get(), combined);
    for (ComplexPolygon& cp : combined.polygons) result.polygons.push_back(std::move(cp));
    return result;
}

// =============================================================================
//  Split / Combine Islands & Lakes
// =============================================================================

Result<std::vector<PolygonFeature>> split_islands_lakes(const ComplexPolygon& complex_polygon) {
    std::vector<PolygonFeature> out;
    if (complex_polygon.empty()) return out;

    std::string error;
    if (!validate_ring(complex_polygon.shell, error)) {
        return invalid<std::vector<PolygonFeature>>("invalid complex polygon", std::move(error));
    }

    // Ch. 28: split keeps the object name and properties of the complex polygon.
    PolygonFeature shell = complex_polygon.shell;
    orient_ring(shell.vertices, /*ccw=*/true);
    shell.has_z = false;
    out.push_back(std::move(shell));

    for (const PolygonFeature& hole : complex_polygon.holes) {
        if (hole.vertices.size() < 3) continue;
        PolygonFeature lake = hole;
        orient_ring(lake.vertices, /*ccw=*/true);
        lake.has_z = false;
        lake.id = complex_polygon.shell.id;
        lake.attributes = complex_polygon.shell.attributes;
        out.push_back(std::move(lake));
    }
    return out;
}

Result<std::vector<PolygonFeature>> split_islands_lakes(const PolygonSet& set) {
    std::vector<PolygonFeature> out;
    for (const ComplexPolygon& cp : set.polygons) {
        auto split = split_islands_lakes(cp);
        if (!split) return split;
        for (PolygonFeature& p : *split) out.push_back(std::move(p));
    }
    return out;
}

Result<PolygonSet> combine_islands_lakes(std::span<const PolygonFeature> polygons) {
    if (polygons.empty()) return PolygonSet{};

    GeosContext c;
    if (!c.ok()) return invalid<PolygonSet>("GEOS context could not be initialised");

    std::string error;
    std::vector<Geom> originals = build_polygon_geoms(c, polygons, error);
    if (!error.empty()) return finite_polygon_set(std::move(error));

    // Islands = unary union of the selection.
    std::vector<Geom> for_union;
    for_union.reserve(originals.size());
    for (const Geom& g : originals) {
        Geom clone(c.get(), GEOSGeom_clone_r(c.get(), g.get()));
        if (!clone) return geos_fail<PolygonSet>(c, "combine failed (clone)");
        for_union.push_back(std::move(clone));
    }
    std::vector<Geom> union_parts = std::move(for_union);
    Geom collection = make_collection(c, GEOS_GEOMETRYCOLLECTION, union_parts);
    if (!collection) return geos_fail<PolygonSet>(c, "combine failed (collection)");
    Geom merged(c.get(), GEOSUnaryUnion_r(c.get(), collection.get()));
    if (!merged) return geos_fail<PolygonSet>(c, "combine failed (union)");

    PolygonSet result;
    read_geometry(c, merged.get(), result);
    if (result.polygons.empty()) return result;

    // Ch. 28: the combined complex polygon uses the name/properties of the
    // lowest selected polygon.
    const std::string keep_id = polygons[0].id;
    const AttributeTable keep_attributes = polygons[0].attributes;
    for (ComplexPolygon& cp : result.polygons) {
        cp.shell.id = keep_id;
        cp.shell.attributes = keep_attributes;
    }

    if (originals.size() < 2) return result;

    // Lakes: intersecting portions of the selection become holes in the
    // complex polygon. Compute the union of all pairwise intersections; each
    // positive-area region is assigned as a hole of the island containing it.
    std::vector<Geom> overlaps;
    for (std::size_t i = 0; i < originals.size(); ++i) {
        for (std::size_t j = i + 1; j < originals.size(); ++j) {
            Geom inter(c.get(),
                       GEOSIntersection_r(c.get(), originals[i].get(), originals[j].get()));
            if (!inter) return geos_fail<PolygonSet>(c, "combine failed (intersection)");
            if (GEOSisEmpty_r(c.get(), inter.get()) == 1) continue;
            double area = 0.0;
            if (GEOSArea_r(c.get(), inter.get(), &area) == 0) continue;
            if (area <= 0.0) continue;  // touching at edges / points: not a lake
            overlaps.push_back(std::move(inter));
        }
    }
    if (overlaps.empty()) return result;

    std::vector<Geom> overlap_union_parts = std::move(overlaps);
    Geom overlap_coll = make_collection(c, GEOS_GEOMETRYCOLLECTION, overlap_union_parts);
    if (!overlap_coll) return geos_fail<PolygonSet>(c, "combine failed (overlap collection)");
    Geom overlap_merged(c.get(), GEOSUnaryUnion_r(c.get(), overlap_coll.get()));
    if (!overlap_merged) return geos_fail<PolygonSet>(c, "combine failed (overlap union)");

    PolygonSet overlap_set;
    read_geometry(c, overlap_merged.get(), overlap_set);
    if (overlap_set.polygons.empty()) return result;

    // GEOS shells of the islands for containment tests.
    std::vector<Geom> shell_geoms;
    shell_geoms.reserve(result.polygons.size());
    for (const ComplexPolygon& cp : result.polygons) {
        Geom g = make_polygon_geom(c, cp.shell, nullptr);
        if (!g) return geos_fail<PolygonSet>(c, "combine failed (shell geometry)");
        shell_geoms.push_back(std::move(g));
    }

    for (const ComplexPolygon& region : overlap_set.polygons) {
        if (region.empty()) continue;
        Geom region_geom = make_polygon_geom(c, region.shell, nullptr);
        if (!region_geom) continue;

        // Locate the island containing the region via an interior sample point.
        std::size_t target = result.polygons.size();
        Geom sample(c.get(), GEOSPointOnSurface_r(c.get(), region_geom.get()));
        if (sample) {
            for (std::size_t k = 0; k < shell_geoms.size(); ++k) {
                if (GEOSContains_r(c.get(), shell_geoms[k].get(), sample.get()) == 1) {
                    target = k;
                    break;
                }
            }
        }
        if (target == result.polygons.size()) {
            for (std::size_t k = 0; k < shell_geoms.size(); ++k) {
                if (GEOSContains_r(c.get(), shell_geoms[k].get(), region_geom.get()) == 1) {
                    target = k;
                    break;
                }
            }
        }
        if (target == result.polygons.size()) continue;

        ComplexPolygon& island = result.polygons[target];
        const double shell_area = island.shell.area();
        const double hole_area = region.shell.area();
        if (hole_area <= 0.0) continue;
        // A region covering the whole island (e.g. identical polygons) would
        // annihilate it; keep the island solid instead.
        if (hole_area >= shell_area - 1e-12 * std::max(1.0, shell_area)) continue;

        PolygonFeature hole = region.shell;
        orient_ring(hole.vertices, /*ccw=*/false);
        hole.has_z = false;
        island.holes.push_back(std::move(hole));
    }

    return result;
}

Result<ComplexPolygon> make_complex_polygon(const PolygonFeature& shell,
                                            std::span<const PolygonFeature> holes) {
    std::string error;
    if (!validate_ring(shell, error)) {
        return invalid<ComplexPolygon>("invalid polygon", std::move(error));
    }
    for (const PolygonFeature& hole : holes) {
        if (!validate_ring(hole, error)) {
            return invalid<ComplexPolygon>("invalid hole", std::move(error));
        }
    }

    GeosContext c;
    if (!c.ok()) return invalid<ComplexPolygon>("GEOS context could not be initialised");

    std::vector<PolygonFeature> hole_list(holes.begin(), holes.end());
    Geom geom = make_polygon_geom(c, shell, holes.empty() ? nullptr : &hole_list);
    if (!geom) return geos_fail<ComplexPolygon>(c, "failed to construct GEOS polygon");
    if (GEOSisValid_r(c.get(), geom.get()) != 1) {
        return invalid<ComplexPolygon>("complex polygon is not geometrically valid (holes must lie inside the shell)");
    }

    ComplexPolygon out;
    if (!read_polygon(c, geom.get(), out)) {
        return invalid<ComplexPolygon>("failed to read GEOS polygon");
    }
    out.shell.id = shell.id;
    out.shell.attributes = shell.attributes;
    return out;
}

// =============================================================================
//  Introspection helpers
// =============================================================================

bool is_valid_polygon(const PolygonFeature& polygon) noexcept {
    try {
        std::string error;
        if (!validate_ring(polygon, error)) return false;
        GeosContext c;
        if (!c.ok()) return false;
        Geom g = make_polygon_geom(c, polygon, nullptr);
        if (!g) return false;
        return GEOSisValid_r(c.get(), g.get()) == 1;
    } catch (...) {
        return false;
    }
}

bool is_ccw_ring(const PolygonFeature& polygon) noexcept {
    return polygon.signed_area() > 0.0;
}

}  // namespace gs::geom
