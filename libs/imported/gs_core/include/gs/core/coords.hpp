#pragma once
// =============================================================================
//  gs_core/coords.hpp — Four-tier coordinate pipeline & page transform
//  (Doc 02 §2.4, Ch. 22, Ch. 30).
//
//  Every map frame applies this exact chain:
//
//    data coordinates
//      --(1) Limits  : recentre on the map limits (limit centre -> page centre)
//      --(2) View    : orthographic tilt foreshortening + CCW view rotation
//      --(3) Scale   : map units per page unit (proportional X/Y option)
//      --(4) Page    : PageTransform2D about the page centre
//                      STRICT order = Scale -> Shear -> Rotate -> Translate
//
//  The page transform matrix is composed as M = T * R * Sh * S (column-vector
//  convention, i.e. Scale is applied to the point first and Translate last),
//  in a centred page coordinate system with +X right and +Y up.
// =============================================================================

#include <gs/core/types.hpp>

#include <cmath>
#include <cstdint>
#include <string>

namespace gs::core {

enum class ProjectionMode : uint8_t { Orthographic, Perspective };

struct MapViewParams {
    ProjectionMode projection{ProjectionMode::Orthographic};
    double rotation_deg{0.0};           // [0, 360] CCW
    double tilt_deg{90.0};              // [0, 90]; 90 = 2D overhead, 30 = default 3D
    double fov_deg{45.0};               // [1, 160]
};

struct MapScaleParams {
    bool proportional_xy{true};
    double x_units_per_page_unit{1.0};
    double y_units_per_page_unit{1.0};
    double z_units_per_page_unit{1.0};
};

// --- Affine 2D matrix (row-major 3x3 homogeneous) ----------------------------
struct PageMatrix2D {
    double m[3][3]{
        {1.0, 0.0, 0.0},
        {0.0, 1.0, 0.0},
        {0.0, 0.0, 1.0},
    };

    [[nodiscard]] constexpr double operator()(int row, int col) const noexcept {
        return m[row][col];
    }
};

// Matrix product a * b (apply b first, then a).
[[nodiscard]] PageMatrix2D operator*(const PageMatrix2D& a, const PageMatrix2D& b) noexcept;

// Apply a homogeneous affine matrix to a 2D point (w = 1).
[[nodiscard]] Point2D apply(const PageMatrix2D& m, const Point2D& p) noexcept;

// Determinant of the upper-left 2x2 linear part.
[[nodiscard]] double determinant(const PageMatrix2D& m) noexcept;

// Page Transform: STRICT application order = Scale -> Shear -> Rotate -> Translate
// (origin = page center). Angles in degrees, CCW positive; lengths in inches.
// shear_dx_dy: X shifts by shear_dx_dy * Y (Y unchanged), e.g. 1.0 shifts X one
// inch right for every inch up.
struct PageTransform2D {
    double x_offset_in{0.0}, y_offset_in{0.0};
    double x_scale{1.0}, y_scale{1.0};
    double rotation_deg{0.0};
    double shear_dx_dy{0.0};

    // Individual stage matrices (in the centred page coordinate system).
    [[nodiscard]] PageMatrix2D scale_matrix() const noexcept;
    [[nodiscard]] PageMatrix2D shear_matrix() const noexcept;
    [[nodiscard]] PageMatrix2D rotation_matrix() const noexcept;
    [[nodiscard]] PageMatrix2D translation_matrix() const noexcept;

    // Composed matrix M = T * R * Sh * S (Scale first, Translate last).
    [[nodiscard]] PageMatrix2D matrix() const noexcept;

    // Forward mapping p' = M * p.
    [[nodiscard]] Point2D apply(const Point2D& p) const noexcept;

    // Inverse mapping p = M^-1 * p'. Returns SingularMatrix when |det| ~ 0.
    [[nodiscard]] Result<Point2D> apply_inverse(const Point2D& p) const noexcept;
    [[nodiscard]] Result<PageMatrix2D> inverted_matrix() const noexcept;

    // True when every parameter equals the identity values within eps.
    [[nodiscard]] bool is_identity(double eps = 1e-12) const noexcept;

    [[nodiscard]] static PageTransform2D identity() noexcept { return PageTransform2D{}; }
};

struct MapCoordinatePipeline {
    std::string target_crs_wkt;
    BBox2D limits;
    MapViewParams view;
    MapScaleParams scale;
    PageTransform2D page_xform;

    [[nodiscard]] bool is_planar_2d_tool_safe() const noexcept {
        return view.projection == ProjectionMode::Orthographic
            && std::abs(view.tilt_deg - 90.0) < 1e-6
            && std::abs(view.rotation_deg) < 1e-6
            && std::abs(page_xform.shear_dx_dy) < 1e-9;
    }

    // Validates parameter ranges (Ch. 22: rotation [0,360], tilt [0,90],
    // fov [1,160], positive finite scales, finite non-inverted limits).
    [[nodiscard]] Result<void> validate() const;

    // Tier 1-4 forward mapping: data coordinates -> page inches.
    // Perspective projection is not a planar 2D mapping and is rejected with
    // ErrorCode::UnsupportedFormat (use the 3D view for perspective maps).
    [[nodiscard]] Result<Point2D> data_to_page(const Point2D& data) const;

    // Exact inverse of data_to_page (fails with SingularMatrix when the chain
    // is not invertible, e.g. tilt == 0 or zero page scale).
    [[nodiscard]] Result<Point2D> page_to_data(const Point2D& page) const;

    // Tier-3 Z scaling: data Z -> page inches (Z is independent of X/Y).
    [[nodiscard]] double data_z_to_page(double z) const noexcept {
        return z / scale.z_units_per_page_unit;
    }

    // Default proportional scale: longest limit side spans `longest_page_in`
    // page units (6 inches by default, Ch. 22 "Default Scale").
    [[nodiscard]] static double default_units_per_page_unit(const BBox2D& limits,
                                                            double longest_page_in = 6.0) noexcept;
};

} // namespace gs::core
