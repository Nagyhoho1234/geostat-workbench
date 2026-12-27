#pragma once
// =============================================================================
//  gs_geom/tspack.hpp — Renka TSPACK Hyperbolic Tension Spline Smoothing
//  (Task T-059, Spec Ch. 28 & Doc 03 §5.2 — Renka 1987)
//
//  Parameterizes polyline / polygon vertices by cumulative chord length and
//  solves the C2 hyperbolic tension spline tridiagonal system under tension
//  parameter sigma in [0, 50] mapped from UI tension_percent in [0%, 100%]:
//    * tension_percent == 0%   -> exact C2 cubic spline (natural / periodic)
//    * tension_percent == 100% -> exact piecewise linear interpolation
//    * Strictly interpolates all original knots at indices k * (insert_points + 1).
// =============================================================================

#include "primitives.hpp"

#include <cstddef>

namespace gs::geom {

struct SmoothOptions {
    /// Number of evenly spaced points inserted between each pair of original
    /// vertices (>= 0; 0 returns original vertices unchanged).
    std::size_t insert_points{4};
    /// UI tension percentage in [0.0, 100.0]: 0% = cubic spline, 100% = linear.
    double tension_percent{50.0};
};

/// Map UI tension percentage [0, 100] to dimensionless hyperbolic tension sigma in [0, 50].
[[nodiscard]] double tension_percent_to_sigma(double tension_percent) noexcept;

/// Smooth an open polyline (2D or 3D) with Renka TSPACK tension spline.
/// Guarantees strict interpolation of every input vertex.
[[nodiscard]] gs::core::Result<PolylineFeature> smooth_polyline_tspack(
    const PolylineFeature& polyline, const SmoothOptions& options = {});

/// Smooth a closed polygon (2D or 3D) with periodic Renka TSPACK tension spline.
/// Guarantees strict interpolation of every input vertex.
[[nodiscard]] gs::core::Result<PolygonFeature> smooth_polygon_tspack(
    const PolygonFeature& polygon, const SmoothOptions& options = {});

}  // namespace gs::geom
