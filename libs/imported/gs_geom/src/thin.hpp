#pragma once
// =============================================================================
//  gs_geom/thin.hpp — Polyline & Polygon Thinning / Simplification
//  (Task T-059, Spec Ch. 28: Keep Every Nth Vertex, Average Points,
//   Douglas-Peucker)
// =============================================================================

#include "primitives.hpp"

#include <cstddef>
#include <cstdint>

namespace gs::geom {

enum class ThinMethod : std::uint8_t {
    KeepEveryNth = 0,
    AveragePoints = 1,
    DouglasPeucker = 2,
};

struct ThinOptions {
    ThinMethod method{ThinMethod::DouglasPeucker};
    std::size_t keep_every_nth{2};   ///< KeepEveryNth: stride >= 1 (1 = keep all).
    std::size_t average_count{2};    ///< AveragePoints: vertices per averaged group >= 1.
    double tolerance{0.0};           ///< DouglasPeucker: max 2D perpendicular deviation >= 0.
};

/// Simplify an open polyline (2D or 3D). Always preserves start and end vertices.
[[nodiscard]] gs::core::Result<PolylineFeature> thin_polyline(
    const PolylineFeature& polyline, const ThinOptions& options = {});

/// Simplify a closed polygon (2D or 3D). Guarantees at least 3 vertices in output.
[[nodiscard]] gs::core::Result<PolygonFeature> thin_polygon(
    const PolygonFeature& polygon, const ThinOptions& options = {});

}  // namespace gs::geom
