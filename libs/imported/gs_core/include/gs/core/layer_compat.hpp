#pragma once
// =============================================================================
//  gs_core/layer_compat.hpp — LayerType enum and the layer compatibility
//  matrix enforced before adding / dragging a layer into a MapFrame
//  (Doc 01 §4, Doc 02 §2.5).
// =============================================================================

#include <cstdint>
#include <vector>

namespace gs::core {

enum class LayerType : uint8_t {
    BaseVector, BaseRaster, Contour, Post, ClassedPost, ColorRelief,
    GridValues, Watershed, Vector1Grid, Vector2Grid, Viewshed,
    PeaksDepressions, Surface3D, Wireframe3D, PointCloud, Drillhole
};

// Number of enumerators in LayerType (0 .. kLayerTypeCount - 1).
inline constexpr uint8_t kLayerTypeCount = 16;

// Checked before adding/dragging any layer into a MapFrame.
//
// Returns true when a layer of type 'candidate' may be added to a map whose
// existing layers are listed in 'existing'. The rules (Doc 01 §4) are:
//   * Vector / grid-overlay layers (Base vector, Contour, Post, Classed Post,
//     1-/2-Grid Vector, Grid Values, Watershed, Peaks & Depressions) are
//     allowed on every map, including maps with a 3D Wireframe (molded vector
//     overlay, no HLR).
//   * Base (raster), Color Relief and 3D Surface are forbidden on a map that
//     already contains a 3D Wireframe; 3D Surface may stack coincident.
//   * Point Cloud and Drillhole are forbidden on a map that already contains
//     a 3D Wireframe, otherwise allowed.
//   * 3D Wireframe is allowed only when every existing layer is a 2D layer
//     (at most one wireframe per map).
//   * Viewshed requires at least one grid-backed layer in the map (Contour,
//     Color Relief, Grid Values, Watershed, 1-/2-Grid Vector, Peaks &
//     Depressions, another Viewshed, or a 3D Surface which is rendered with a
//     temporary orthographic / tilt = 90° pass) and is forbidden with a 3D
//     Wireframe.
//   * An empty map accepts every candidate except Viewshed.
//   * Out-of-range LayerType values are never compatible.
[[nodiscard]] bool is_layer_compatible(const std::vector<LayerType>& existing,
                                       LayerType candidate) noexcept;

} // namespace gs::core
