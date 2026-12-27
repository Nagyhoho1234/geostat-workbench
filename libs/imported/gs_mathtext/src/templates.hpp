#pragma once
// =============================================================================
//  gs_mathtext/templates.hpp — .LBT nestable text template layout
//  (Task T-013, Spec Ch. 28 "Text Editor Template Library", Doc 04 §5.6).
//
//  A Template Library is an ordered list of templates (.lbt.json, Doc 04 §5.6):
//
//    { name, main_symbol_font, main_symbol_index,
//      strings: [{ text, x, y, font, align }],
//      lines:   [{ x1, y1, x2, y2, extend_mode }] }
//
//  plus the nestable extension used by the Ch. 28 "division inside square
//  root" example: a string field may itself hold a nested template reference
//  (`template` + optional `positions`).  Nested references are expanded
//  recursively at layout time; a reference may also be written inline in a
//  string's `text` as "<template-name>" (or "{{template-name}}") so that a
//  template can be embedded inside another template or inside a text block.
//
//  Coordinates in the source model are offsets from the template's zero
//  point (the main symbol origin), in pixels at a 96 DPI / 72 pt scale, positive
//  x to the right and positive y UP (Ch. 28 "Sub Position").  Template units
//  are converted to layout points by (font_size_pt / 72.0) * (96.0 / 100.0)? —
//  no: the source offsets are already in the same "px" units at which the
//  template was authored; layout_template() scales everything uniformly by
//  `unit_scale` (default 1.0, meaning 1 source unit == 1 layout point).
//
//  Layout result:
//    * every string field is laid out with layout_mathtext() and anchored at
//      its (x, y) offset according to `align` (LbtAlign: 0=Left/Top,
//      1=Center, 2=Right, 3=Bottom, combined as a bitmask where
//      bit0..1 horizontal and bit2..3 vertical, see LbtAlign).
//    * every line is emitted as a LineSegment whose length is fixed, or
//      extended in the direction selected by `extend_mode` to the template's
//      content bounds.
//    * nested templates are laid out recursively, each nested glyph keeping
//      the nested template's own offsets translated by the string field's
//      (x, y).  `field_index` identifies the top-level string field that owns
//      the glyph; `main_symbol` marks the glyph of the root template's main
//      symbol.
// =============================================================================

#include "layout.hpp"

#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gs::mathtext {

// --- .LBT model (Doc 04 §5.6) ---------------------------------------------------

// String alignment.  Bits 0..1 select horizontal alignment (0=Left, 1=Center,
// 2=Right); bits 2..3 select vertical alignment (0=Top, 1=Center, 2=Bottom,
// 3=Baseline).  The value 0 therefore means "Left/Top", the Ch. 28 default.
enum class LbtAlign : uint8_t {
    LeftTop = 0,
    LeftCenter = 1 << 2,
    LeftBottom = 2 << 2,
    RightTop = 2,
    CenterTop = 1,
    CenterBaseline = 3,
    CenterCenter = 1 | (1 << 2),
    CenterBottom = 1 | (2 << 2),
    RightCenter = 2 | (1 << 2),
    RightBottom = 2 | (2 << 2)
};

[[nodiscard]] constexpr uint8_t lbt_h_align(LbtAlign a) noexcept {
    return static_cast<uint8_t>(a) & 0x03u;
}
[[nodiscard]] constexpr uint8_t lbt_v_align(LbtAlign a) noexcept {
    return (static_cast<uint8_t>(a) >> 2) & 0x03u;
}
[[nodiscard]] constexpr LbtAlign lbt_make_align(uint8_t h, uint8_t v) noexcept {
    return static_cast<LbtAlign>((h & 0x03u) | ((v & 0x03u) << 2));
}

// Line extension mode (Ch. 28 "Line Alignment": Extend Right/Left/Top/Bottom).
enum class LbtExtendMode : uint8_t {
    None = 0,       // fixed-length line between (x1, y1) and (x2, y2)
    Right = 1,      // extend horizontally to the content's right edge
    Left = 2,       // extend horizontally to the content's left edge
    Top = 3,        // extend vertically to the content's top edge
    Bottom = 4      // extend vertically to the content's bottom edge
};

struct LbtStringField {
    std::string text;                 // math-text content (may reference <nested> templates)
    double x{0.0};
    double y{0.0};
    MathTextStyle font;               // "font" in .lbt.json: family + style flags
    double font_size_pt{10.0};        // base size of this string
    LbtAlign align{LbtAlign::LeftTop};

    // Nested template reference (Ch. 28 "Templates can be embedded within
    // other templates").  When non-empty, the referenced template is laid out
    // at this field's (x, y) in addition to `text`.
    std::string template_name;
    // Optional Sub Position offsets applied to the nested template's origin.
    double sub_x{0.0};
    double sub_y{0.0};
};

struct LbtLine {
    double x1{0.0};
    double y1{0.0};
    double x2{0.0};
    double y2{0.0};
    LbtExtendMode extend_mode{LbtExtendMode::None};
    double thickness{0.5};
    core::ColorRGBA color{0, 0, 0, 255};
};

struct LbtTemplate {
    std::string name;
    std::string main_symbol_font{"MSI Default Symbols"};
    uint32_t main_symbol_index{0};    // 0-based glyph index (script/ANSI code = index + 32)
    std::vector<LbtStringField> strings;
    std::vector<LbtLine> lines;
};

struct LbtLibrary {
    std::vector<LbtTemplate> templates;

    [[nodiscard]] const LbtTemplate* find(std::string_view name) const noexcept;
};

// --- Layout results ---------------------------------------------------------------

struct LbtFieldLayout {
    std::size_t field_index{0};       // index into the root template's strings
    std::size_t first_glyph{0};
    std::size_t glyph_count{0};
    LayoutBox bbox;                   // bbox of the field's glyphs (zero box if empty)
    std::size_t first_line{0};
    std::size_t line_count{0};
    std::string template_name;        // nested template rendered by this field, if any
};

struct TemplateLayout {
    MathTextLayout text;              // glyphs, lines and decorations (template lines)
    std::vector<LbtFieldLayout> fields;
    std::vector<GlyphPlacement> main_symbol_glyphs;  // main symbol of the root template
    LayoutBox bbox;                   // union of glyphs, field boxes and template lines
    double width{0.0};
    double height{0.0};
    bool truncated{false};            // nesting exceeded max_depth (cycle guard)
};

struct TemplateLayoutOptions {
    double font_size_pt{10.0};            // base font size for strings without their own
    MathTextStyle base_style{};
    const FontMetrics* metrics{nullptr};  // nullptr => default_font_metrics()
    double unit_scale{1.0};               // source offset unit -> layout points
    std::size_t max_depth{16};            // maximum nesting depth (cycle guard)
    // Main symbol is rendered as a glyph when > 0 (the glyph index + 32 ANSI
    // code is emitted with `main_symbol_font`); index 0 is the empty symbol.
    bool render_main_symbol{true};
};

// --- Parsing / serialization (.lbt.json) ------------------------------------------
// The JSON schema is Doc 04 §5.6 with the optional `template` / `sub_x` /
// `sub_y` nesting fields on strings and `thickness` / `color` on lines.
// All functions are total and report failures through core::Result.

[[nodiscard]] core::Result<LbtLibrary> parse_lbt_json(std::string_view json);
[[nodiscard]] std::string serialize_lbt_json(const LbtLibrary& library);

// --- Layout ------------------------------------------------------------------------
// Lays out the named template from `library`.  Returns InvalidArgument when the
// template does not exist.  Nested references are resolved recursively; missing
// nested templates are laid out as nothing and flagged through `truncated`,
// while cycles are broken at `max_depth`.
[[nodiscard]] core::Result<TemplateLayout> layout_template(const LbtLibrary& library,
                                                           std::string_view name,
                                                           const TemplateLayoutOptions& options = {});

// Lays out an in-memory template using `library` to resolve nested references.
[[nodiscard]] TemplateLayout layout_template(const LbtTemplate& tmpl,
                                             const LbtLibrary& library,
                                             const TemplateLayoutOptions& options = {});

// Lays out a template that has no nested references (empty library).
[[nodiscard]] TemplateLayout layout_template(const LbtTemplate& tmpl,
                                             const TemplateLayoutOptions& options = {});

}  // namespace gs::mathtext
