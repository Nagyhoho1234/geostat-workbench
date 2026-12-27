#pragma once
// =============================================================================
//  gs_geom/layout.hpp — Object layout engine (Task T-063, Ch. 30 "Selecting and
//  Arranging Objects").
//
//  Pure geometry/layout services used by the scene + 2D renderer:
//
//    * 6-parameter page transform per object: X Offset, Y Offset, X Scale,
//      Y Scale, Rotation, Shear. The parameters ARE gs::core::PageTransform2D
//      (T-005) and are applied in the STRICT order
//          Scale -> Shear -> Rotate -> Translate
//      about the CENTRE OF THE PAGE. In the untransformed state the object's
//      centre coincides with the page centre.
//    * Page setup: page sizes (Letter, Legal, Tabloid/Ledger, A4, custom),
//      orientation, margins and the centred margin box.
//    * Align (Left, Center, Right, Top, Middle, Bottom) and Distribute
//      (Horizontal, Vertical) relative to the selection bounding box, or to
//      the page margins when "Align to Margins" is active.
//    * Size to Reference (Width, Height, Both). The reference object is the
//      FRONT-MOST selected object, i.e. the LAST object in the z-ordered list.
//    * Z-order: Bring to Front / Bring Forward / Send to Back / Send Backward.
//    * Hit-test (front-most object under a point, plus the full front-to-back
//      list for CTRL+click cycling) and Block Select in the two Ch. 30 modes:
//      Exact containment ("Rectangle must fully surround") vs Intersection
//      ("any portion of their bounding boxes within the rectangle").
//
//  ---------------------------------------------------------------------------
//  Coordinate conventions
//  ---------------------------------------------------------------------------
//  * All page geometry is in INCHES in the centred page coordinate system of
//    gs::core: +X right, +Y up, origin at the centre of the page, so the page
//    rectangle for a W x H page is [-W/2, +W/2] x [-H/2, +H/2].
//  * +Y is UP: the TOP margin trims ymax, the BOTTOM margin trims ymin, the
//    LEFT margin trims xmin and the RIGHT margin trims xmax.
//  * A LayoutObject stores its untransformed bounds (`local_bounds`) around
//    its own centre (local origin) and its 6-parameter `transform` which maps
//    local coordinates directly to page coordinates:
//        page_point = transform.apply(local_point)
//    The object's page-space bounding box (AABB) is therefore the axis-aligned
//    bounding box of the four transformed corners of `local_bounds`. With the
//    identity transform and local bounds centred on the origin, the object
//    sits exactly at the centre of the page, as required by Ch. 30.
//  * Z-order (paint order) is the order of the object span everywhere in this
//    API: index 0 = BACK (bottom of the Contents window, painted first), the
//    last index = FRONT (top of the Contents window, painted last). The
//    "front-most" object is the highest index.
//
//  ---------------------------------------------------------------------------
//  Behavioural contracts
//  ---------------------------------------------------------------------------
//  * Locked objects (Ch. 30 "Lock Position"): cannot be moved by
//    move_object() (returns InvalidArgument) and are skipped (left untouched)
//    by align_objects() / distribute_objects(), which still include them in
//    the selection bounding box. Locked objects CAN still be rotated and
//    resized (Ch. 30: "Objects that are locked can be resized, edited, and
//    rotated").
//  * Invisible objects (visible == false) are ignored by hit_test(),
//    hit_test_all() and block_select(); they still take part in align /
//    distribute / size when passed in the selection span.
//  * Align needs >= 2 objects (bounding-box mode) or >= 1 object (Align to
//    Margins). Distribute needs >= 3 objects (bounding-box mode) or >= 2
//    objects (Align to Margins). Violations return ErrorCode::InvalidArgument
//    and leave every object unchanged.
//  * Distribute keeps the outermost objects (first and last in centre order)
//    fixed in bounding-box mode and puts the interior objects between them
//    with equal gaps. When the objects do not fit, the gap is negative and
//    the objects are distributed with equal overlap (Ch. 30). In Align to
//    Margins mode ALL objects are distributed between the margins and the
//    outermost objects move to the margins as well.
//  * Size to Reference resizes every non-reference object to the reference's
//    width and/or height, preserving each object's own bounding-box CENTRE.
//    The reference itself never changes. Objects already equal to the
//    reference size in the requested dimension(s) are left untouched and are
//    not counted in SizeOutcome::resized.
//  * set_object_page_bounds() solves the 2x2 linear system that maps the
//    object's (rotation, shear) parameters to its page-space width/height, so
//    for the common axis-aligned case (rotation == 0, shear == 0) and for
//    rotated/sheared objects whose AABB extent is not singular the resulting
//    bounding box is EXACTLY the target box. When the AABB width and height
//    are linearly dependent on the scale parameters (e.g. a square rotated by
//    45 degrees, whose AABB can never be non-square) the scale parameters are
//    multiplied by the requested width/height ratios instead. The solved
//    x_scale / y_scale are positive (the object's orientation is preserved by
//    its rotation parameter, not by the sign of its scale).
//  * All operations are atomic: on error every object is left unchanged.
//  * Non-finite inputs and targets are rejected with ErrorCode::InvalidArgument.
// =============================================================================

#include <gs/core/coords.hpp>
#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gs::geom {

// =============================================================================
//  Page setup, sizes and margins
// =============================================================================

// Predefined page sizes (Ch. 30 "Layout Tab Commands | Size").
// Tabloid and Ledger are the same 11 x 17 in sheet.
enum class PageSize : std::uint8_t {
    Letter = 0,   // 8.5 x 11 in
    Legal = 1,    // 8.5 x 14 in
    Tabloid = 2,  // 11 x 17 in (Tabloid / Ledger)
    A4 = 3,       // 210 x 297 mm
    Custom = 4,   // uses PageSetup::custom_width_in / custom_height_in
};

enum class PageOrientation : std::uint8_t { Portrait = 0, Landscape = 1 };

// Predefined margin sizes (Ch. 30 "Margins | Select a predefined margin size").
enum class MarginPreset : std::uint8_t {
    None = 0,    // 0 in
    Narrow = 1,  // 0.25 in
    Normal = 2,  // 0.5 in
    Wide = 3,    // 1.0 in
};

// Portrait width of a predefined page size in inches. For PageSize::Custom the
// Letter width is returned; custom sizes live on PageSetup::custom_*.
[[nodiscard]] double page_size_width_in(PageSize size) noexcept;

// Portrait height of a predefined page size in inches.
[[nodiscard]] double page_size_height_in(PageSize size) noexcept;

// Page margins in inches. All margins must be finite and >= 0.
struct Margins {
    double left{0.5};
    double right{0.5};
    double top{0.5};
    double bottom{0.5};

    // Widening preset: None = 0, Narrow = 0.25, Normal = 0.5, Wide = 1.0 in.
    [[nodiscard]] static Margins from_preset(MarginPreset preset) noexcept;
};

// Complete page description: size + orientation + margins.
struct PageSetup {
    PageSize size{PageSize::Letter};
    PageOrientation orientation{PageOrientation::Portrait};
    double custom_width_in{8.5};   // used only when size == PageSize::Custom
    double custom_height_in{11.0}; // used only when size == PageSize::Custom
    Margins margins{};

    // Page width / height in inches AFTER orientation (landscape swaps them).
    [[nodiscard]] double width_in() const noexcept;
    [[nodiscard]] double height_in() const noexcept;

    // Whole page rectangle in centred page coordinates:
    //   [-width/2, +width/2] x [-height/2, +height/2].
    [[nodiscard]] gs::core::BBox2D page_bounds() const noexcept;

    // Drawable area inside the margins in centred page coordinates:
    //   xmin = -W/2 + left,  xmax = +W/2 - right,
    //   ymin = -H/2 + bottom, ymax = +H/2 - top.
    [[nodiscard]] gs::core::BBox2D margin_box() const noexcept;

    // Validates: finite positive page size, finite non-negative margins and a
    // margin box with positive width and height (left+right < W, top+bottom < H).
    // Errors: ErrorCode::InvalidArgument.
    [[nodiscard]] gs::core::Result<void> validate() const;

    void apply_margin_preset(MarginPreset preset) noexcept {
        margins = Margins::from_preset(preset);
    }
};

// =============================================================================
//  Axis-aligned bounding-box helpers (closed intervals, inclusive edges)
// =============================================================================

[[nodiscard]] double bounds_width(const gs::core::BBox2D& box) noexcept;
[[nodiscard]] double bounds_height(const gs::core::BBox2D& box) noexcept;
[[nodiscard]] gs::core::Point2D bounds_center(const gs::core::BBox2D& box) noexcept;
[[nodiscard]] gs::core::BBox2D bounds_from_center_size(gs::core::Point2D center, double width,
                                                       double height) noexcept;

// True when all four coordinates are finite.
[[nodiscard]] bool bounds_finite(const gs::core::BBox2D& box) noexcept;

// Returns the box with xmin <= xmax and ymin <= ymax (swaps inverted bounds).
[[nodiscard]] gs::core::BBox2D normalized_bbox(const gs::core::BBox2D& box) noexcept;

// Exact containment: `inner` lies completely inside `outer`. Edges may touch
// (outer.xmin <= inner.xmin && inner.xmax <= outer.xmax, same for y).
[[nodiscard]] bool bbox_contains(const gs::core::BBox2D& outer,
                                 const gs::core::BBox2D& inner) noexcept;

// Intersection: the two closed boxes share at least one point. Boxes that only
// touch along an edge or at a corner count as intersecting.
[[nodiscard]] bool bbox_intersects(const gs::core::BBox2D& a,
                                   const gs::core::BBox2D& b) noexcept;

// Point-in-box test; points on the border are inside.
[[nodiscard]] bool bbox_contains_point(const gs::core::BBox2D& box,
                                       gs::core::Point2D point) noexcept;

// =============================================================================
//  Layout objects
// =============================================================================

// One object on the page with its 6-parameter page transform.
struct LayoutObject {
    std::uint64_t id{0};
    std::string name{};
    // Untransformed bounds in object-local page units, around the object
    // centre (local origin). The identity transform places the object at the
    // centre of the page.
    gs::core::BBox2D local_bounds{};
    // Six page transformation parameters about the page centre:
    // X/Y offset (in), X/Y scale, rotation (degrees CCW), shear (dx/dy).
    gs::core::PageTransform2D transform{};
    bool locked{false};   // Lock Position: cannot be moved (align/distribute/move)
    bool visible{true};   // invisible objects are skipped by hit-test/block-select
};

// Page-space axis-aligned bounding box of the object: the AABB of the four
// transformed corners of normalized_bbox(local_bounds).
[[nodiscard]] gs::core::BBox2D object_page_bounds(const LayoutObject& object) noexcept;

// Union of the page bounds of all objects (zero box when the span is empty).
[[nodiscard]] gs::core::BBox2D selection_bounds(std::span<const LayoutObject> objects) noexcept;

// =============================================================================
//  6-parameter page transform
// =============================================================================

// Validates the six parameters: all finite, |x_scale| and |y_scale| > 1e-12
// (non-singular). Non-finite => InvalidArgument; zero scale => SingularMatrix.
[[nodiscard]] gs::core::Result<void> validate_page_transform(
    const gs::core::PageTransform2D& transform);

// Decomposes an affine 2x3 matrix back into the 6 page-transform parameters so
// that page_transform_from_matrix(M).matrix() reproduces M. The linear part is
// factored as R(rotation) * [[x_scale, shear*y_scale], [0, y_scale]]:
//   x_scale = |column 0| > 0, rotation = atan2(l10, l00) in [0, 360),
//   y_scale = -sin(rot)*l01 + cos(rot)*l11, shear = row0col1 / y_scale.
// Errors: InvalidArgument when M is not affine / non-finite, SingularMatrix
// when the linear part cannot be represented (zero x or y scale).
[[nodiscard]] gs::core::Result<gs::core::PageTransform2D> page_transform_from_matrix(
    const gs::core::PageMatrix2D& matrix);

// Replaces the object's six transform parameters after validation.
[[nodiscard]] gs::core::Result<void> set_page_transform(LayoutObject& object,
                                                        const gs::core::PageTransform2D& transform);

// "Identity (Clear Transform)": resets all six parameters to identity so the
// object returns to the page centre at its original size (Ch. 30).
void reset_page_transform(LayoutObject& object) noexcept;

// Translates the object by (dx_in, dy_in) page inches. Because translation is
// the LAST stage of the page transform, the page bounds move by exactly
// (dx_in, dy_in) regardless of scale, shear and rotation.
// Errors: InvalidArgument for non-finite deltas, a locked object, or an
// invalid existing transform.
[[nodiscard]] gs::core::Result<void> move_object(LayoutObject& object, double dx_in,
                                                 double dy_in);

// Rotates the object counterclockwise by `degrees_ccw` about its current
// page-space bounding-box centre (Ch. 30 "Rotate": positive = CCW, negative =
// CW). The centre stays fixed; locked objects may still be rotated.
// Errors: InvalidArgument for a non-finite angle or invalid transform.
[[nodiscard]] gs::core::Result<void> rotate_object(LayoutObject& object, double degrees_ccw);

// Resizes and repositions the object so that its page-space bounding box
// equals `target` exactly: sets x_scale / y_scale keeping rotation and shear,
// then shifts the offsets so the bounds centre equals the target centre.
// `target` must be finite and have positive width and height (ErrorCode::
// InvalidArgument otherwise). Locked objects may still be resized.
// See the file header for the exact-solve / multiplicative-fallback rule.
[[nodiscard]] gs::core::Result<void> set_object_page_bounds(LayoutObject& object,
                                                            const gs::core::BBox2D& target);

// =============================================================================
//  Align / Distribute
// =============================================================================

enum class AlignEdge : std::uint8_t {
    Left = 0,    // align left edges
    CenterX = 1, // centre horizontally
    Right = 2,   // align right edges
    Top = 3,     // align top edges (+Y is up)
    Middle = 4,  // centre vertically
    Bottom = 5,  // align bottom edges
};

// Shared options for align_objects() and distribute_objects().
struct AlignOptions {
    // false: align/distribute within the selection bounding box.
    // true : align/distribute against the page margins (PageSetup::margin_box).
    bool align_to_margins{false};
    PageSetup page{};
};

struct AlignOutcome {
    std::size_t moved{0};           // objects whose position actually changed
    std::size_t skipped_locked{0};  // locked objects left in place
    gs::core::BBox2D reference{};   // bounding box (or margin box) aligned to
};

// Aligns the objects to one edge / centre line of the reference box (the
// union of their page bounds, or the page margin box when align_to_margins).
// Locked objects are skipped but still contribute to the union box.
// Errors: InvalidArgument when the selection is empty, when bounding-box mode
// has fewer than two objects, when the page setup is invalid in margins mode,
// or when any object has non-finite bounds / an invalid transform.
[[nodiscard]] gs::core::Result<AlignOutcome> align_objects(
    std::span<LayoutObject> objects, AlignEdge edge, const AlignOptions& options = {});

enum class DistributeAxis : std::uint8_t { Horizontal = 0, Vertical = 1 };

struct DistributeOutcome {
    std::size_t moved{0};           // objects whose position actually changed
    std::size_t skipped_locked{0};  // locked objects left in place
    double gap{0.0};                // constant gap between consecutive objects
                                    // (negative => equal overlap)
    gs::core::BBox2D reference{};   // selection bounds / margin box used
};

// Distributes the objects with equal spacing along an axis.
//  * Bounding-box mode (>= 3 objects): objects are ordered by their bounds
//    centre along the axis; the first and last stay fixed and the interior
//    objects are placed between them with equal gaps.
//  * Align-to-Margins mode (>= 2 objects): every object is placed between the
//    margin edges with equal gaps (the outermost objects move to the margins).
// If the objects do not fit, gap < 0 and they overlap equally (Ch. 30).
// Locked objects are skipped but still contribute to the ordering and bounds.
[[nodiscard]] gs::core::Result<DistributeOutcome> distribute_objects(
    std::span<LayoutObject> objects, DistributeAxis axis, const AlignOptions& options = {});

// =============================================================================
//  Size to Reference ("Size Both")
// =============================================================================

enum class SizeTarget : std::uint8_t {
    Width = 0,   // match the reference width
    Height = 1,  // match the reference height
    Both = 2,    // match both width and height (Layout | Arrange | Size Both)
};

struct SizeOutcome {
    std::size_t resized{0};         // non-reference objects whose size changed
    std::size_t reference_index{0}; // index of the reference in the input span
    std::uint64_t reference_id{0};  // id of the reference object
    gs::core::BBox2D reference{};   // reference object's page bounds
};

// Sizes every selected object to the reference object's width / height.
// The REFERENCE OBJECT is the FRONT-MOST selected object = the LAST element
// of the z-ordered span. The reference never changes. Every other object is
// resized about its own bounding-box centre (the centre is preserved); locked
// objects are resized too (Ch. 30). Requires at least two objects.
// Errors: InvalidArgument for fewer than two objects, non-finite bounds or an
// invalid transform; SingularMatrix when the reference has zero extent and
// that dimension is requested. A non-reference object that cannot be resized
// (degenerate local bounds with zero extent in the target dimension) is left
// untouched and not counted.
[[nodiscard]] gs::core::Result<SizeOutcome> size_to_reference(
    std::span<LayoutObject> objects, SizeTarget target);

// =============================================================================
//  Z-order
// =============================================================================

enum class ZMove : std::uint8_t {
    BringToFront = 0,  // selected objects to the front, relative order kept
    BringForward = 1,  // each selected object one position forward (toward front)
    SendToBack = 2,    // selected objects to the back, relative order kept
    SendBackward = 3,  // each selected object one position backward (toward back)
};

// Computes the new bottom-to-top z-order (as object ids) after applying `move`
// to the objects whose ids are in `selected_ids`. The input order of
// `objects` is the current bottom-to-top z-order. Unknown selected ids are
// rejected with ErrorCode::InvalidArgument; duplicate ids collapse.
[[nodiscard]] gs::core::Result<std::vector<std::uint64_t>> reorder_z(
    std::span<const LayoutObject> objects, std::span<const std::uint64_t> selected_ids,
    ZMove move);

// Reorders a z-ordered object list according to `order_bottom_to_top`, which
// must list every object id exactly once. Errors: InvalidArgument on any
// missing / unknown / duplicated id.
[[nodiscard]] gs::core::Result<std::vector<LayoutObject>> apply_z_order(
    std::span<const LayoutObject> objects,
    std::span<const std::uint64_t> order_bottom_to_top);

// =============================================================================
//  Hit-test and Block Select
// =============================================================================

// All visible objects whose page bounds contain `page_point` (inclusive
// edges), in FRONT-TO-BACK order (highest z index first = cycling order for
// repeated CTRL+click, Ch. 30). Non-finite point => empty.
[[nodiscard]] std::vector<std::size_t> hit_test_all(std::span<const LayoutObject> objects,
                                                    gs::core::Point2D page_point);

// The FRONT-MOST visible object under the point: index into `objects`, or
// nullopt when no object is hit. Non-finite point => nullopt.
[[nodiscard]] std::optional<std::size_t> hit_test(std::span<const LayoutObject> objects,
                                                  gs::core::Point2D page_point) noexcept;

// Block-select mode (Ch. 30 Options | Selection: "Rectangle must fully
// surround").
enum class BlockSelectMode : std::uint8_t {
    ExactContainment = 0,  // only objects FULLY surrounded by the rectangle
    Intersection = 1,      // any object with ANY portion of its bounds inside
};

// Selects the visible objects matched by the block-select rectangle. The
// rectangle may be given with corners in any order (it is normalized). The
// returned indices are in bottom-to-top z-order and reference the input span.
//  * ExactContainment: rect.xmin <= obj.xmin && obj.xmax <= rect.xmax and
//    rect.ymin <= obj.ymin && obj.ymax <= rect.ymax (touching edges allowed).
//  * Intersection: the closed boxes share at least one point (touching edges
//    or corners count as intersecting; disjoint boxes never match).
// A non-finite rectangle selects nothing.
[[nodiscard]] std::vector<std::size_t> block_select(std::span<const LayoutObject> objects,
                                                    gs::core::BBox2D rect,
                                                    BlockSelectMode mode);

}  // namespace gs::geom
