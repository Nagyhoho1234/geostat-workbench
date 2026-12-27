// =============================================================================
//  gs_core/layer_compat.cpp — 16 x 16 layer compatibility truth table
//  (Doc 01 §4, Doc 02 §2.5).
// =============================================================================

#include <gs/core/layer_compat.hpp>

#include <array>
#include <cstddef>
#include <vector>

namespace gs::core {
namespace {

constexpr std::size_t kCount = static_cast<std::size_t>(kLayerTypeCount);

static_assert(kCount == 16, "LayerType must contain exactly 16 enumerators");
static_assert(static_cast<uint8_t>(LayerType::BaseVector) == 0);
static_assert(static_cast<uint8_t>(LayerType::Drillhole) == 15);

// Layers that may coexist with a 3D Wireframe (molded vector / grid-vector
// overlays). Raster, ColorRelief, Viewshed, and all 3D / specialized layers
// are forbidden alongside Wireframe3D regardless of insertion order.
constexpr bool wireframe_compatible_layer(LayerType t) noexcept {
    switch (t) {
        case LayerType::BaseVector:
        case LayerType::Contour:
        case LayerType::Post:
        case LayerType::ClassedPost:
        case LayerType::GridValues:
        case LayerType::Watershed:
        case LayerType::Vector1Grid:
        case LayerType::Vector2Grid:
        case LayerType::PeaksDepressions:
            return true;
        case LayerType::BaseRaster:
        case LayerType::ColorRelief:
        case LayerType::Viewshed:
        case LayerType::Surface3D:
        case LayerType::Wireframe3D:
        case LayerType::PointCloud:
        case LayerType::Drillhole:
            return false;
    }
    return false;
}

// Existing layers that supply a grid a new Viewshed can be computed from.
// Surface3D is grid-backed and the Viewshed row is explicitly Allowed for a
// map containing a 3D Surface (temporary orthographic, tilt = 90°).
// Wireframe3D is excluded: a Viewshed is always forbidden with a wireframe.
constexpr bool provides_grid_source(LayerType t) noexcept {
    switch (t) {
        case LayerType::Contour:
        case LayerType::ColorRelief:
        case LayerType::GridValues:
        case LayerType::Watershed:
        case LayerType::Vector1Grid:
        case LayerType::Vector2Grid:
        case LayerType::Viewshed:
        case LayerType::PeaksDepressions:
        case LayerType::Surface3D:
            return true;
        case LayerType::BaseVector:
        case LayerType::BaseRaster:
        case LayerType::Post:
        case LayerType::ClassedPost:
        case LayerType::Wireframe3D:
        case LayerType::PointCloud:
        case LayerType::Drillhole:
            return false;
    }
    return false;
}

// Single-cell rule: may 'candidate' be added to a map that contains 'existing'?
constexpr bool cell(LayerType existing, LayerType candidate) noexcept {
    switch (candidate) {
        case LayerType::BaseVector:
        case LayerType::Contour:
        case LayerType::Post:
        case LayerType::ClassedPost:
        case LayerType::GridValues:
        case LayerType::Watershed:
        case LayerType::Vector1Grid:
        case LayerType::Vector2Grid:
        case LayerType::PeaksDepressions:
            // Vector / overlay layers: allowed on every map, including a map
            // with a 3D Wireframe (molded, no HLR).
            return true;

        case LayerType::BaseRaster:
        case LayerType::ColorRelief:
        case LayerType::Surface3D:
        case LayerType::PointCloud:
        case LayerType::Drillhole:
            // Forbidden only against an existing 3D Wireframe. (A 3D Surface
            // may stack coincident with another 3D Surface.)
            return existing != LayerType::Wireframe3D;

        case LayerType::Wireframe3D:
            // At most one wireframe, and only alongside wireframe-compatible
            // vector/overlay layers (symmetric with the forbidden-against-wireframe
            // rules for BaseRaster, ColorRelief, Viewshed, Surface3D, PointCloud,
            // Drillhole, and Wireframe3D).
            return wireframe_compatible_layer(existing);

        case LayerType::Viewshed:
            // Requires a grid-backed layer; forbidden with a wireframe.
            return provides_grid_source(existing);
    }
    return false;
}

constexpr std::array<std::array<bool, kCount>, kCount> build_matrix() noexcept {
    std::array<std::array<bool, kCount>, kCount> matrix{};
    for (std::size_t c = 0; c < kCount; ++c) {
        for (std::size_t e = 0; e < kCount; ++e) {
            matrix[c][e] = cell(static_cast<LayerType>(e), static_cast<LayerType>(c));
        }
    }
    return matrix;
}

// matrix[candidate][existing]
constexpr auto kCompatibilityMatrix = build_matrix();

} // namespace

bool is_layer_compatible(const std::vector<LayerType>& existing,
                         LayerType candidate) noexcept {
    const std::size_t c = static_cast<std::size_t>(candidate);
    if (c >= kCount) {
        return false;
    }
    // Viewshed is a whole-map rule rather than a purely pairwise one: it needs
    // at least one grid-backed layer somewhere in the map (Point Cloud +
    // Surface 3D satisfies it even though Point Cloud alone does not) and is
    // always forbidden alongside a 3D Wireframe.
    if (candidate == LayerType::Viewshed) {
        bool has_grid_source = false;
        for (const LayerType e : existing) {
            const std::size_t idx = static_cast<std::size_t>(e);
            if (idx >= kCount) {
                return false;
            }
            if (e == LayerType::Wireframe3D) {
                return false;
            }
            if (provides_grid_source(e)) {
                has_grid_source = true;
            }
        }
        return has_grid_source;
    }
    for (const LayerType e : existing) {
        const std::size_t idx = static_cast<std::size_t>(e);
        if (idx >= kCount) {
            return false;
        }
        if (!kCompatibilityMatrix[c][idx]) {
            return false;
        }
    }
    return true;
}

} // namespace gs::core
