#pragma once
// =============================================================================
//  gs_mathtext/layout.hpp — Math-Text glyph layout engine (Task T-013,
//  Spec App. B "Math Text Instructions").
//
//  layout_mathtext() turns an Appendix B math-text string (or a parsed
//  MathTextDoc) into positioned glyphs, lines and decoration rules:
//
//    * Coordinates are in points, x to the right and y UP (plot space).  The
//      local origin (0, 0) is the pen start of the first line on its baseline;
//      following baselines are laid out downwards (negative y).
//    * Every glyph carries its baseline origin (x, y), advance width and
//      ascent/descent obtained from a FontMetrics provider.  Without a
//      provider a deterministic built-in metric table is used (Helvetica AFM
//      advances for ASCII, a small Symbol-font table for symbol sets).
//    * \upX / \dnX shift the baseline by (X/100) * current font size
//      (MathTextStateMachine::baseline_shift is in em of the base font size).
//    * \fsX scales the font cumulatively; the baseline shift follows the
//      currently active size, exactly as in App. B.
//    * \spX / \rpX save and restore the pen position (x AND baseline) within
//      the current line, which allows overlaid superscript/subscript
//      constructions such as a large operator with limits above and below.
//      An \rpX whose slot was never saved returns to the line start / baseline 0.
//    * \n starts a new line.  As required by App. B, every line starts again
//      with the base text properties (style, size, baseline 0, cleared \sp).
//    * Braces restore text properties only (MathTextStateMachine).
//    * Underline and strikethrough are emitted as LineSegment rules, merging
//      adjacent glyphs of the same line / size / colour into one segment.
//    * Horizontal / vertical alignment uses the FontStyle encoding
//      (h: 0=Left, 1=Center, 2=Right; v: 0=Top, 1=Baseline, 2=Bottom,
//      3=Center) and positions the reference point (0, 0) relative to the
//      block's typographic bounding box.
//
//  Bounding boxes are typographic (layout) boxes: horizontally a glyph spans
//  its advance width from x to x + advance; vertically it spans
//  [y - descent, y + ascent].  MathTextLayout::bbox is the union of every
//  glyph box and decoration rule; empty text yields a zero box.
// =============================================================================

#include "parser.hpp"

#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace gs::mathtext {

// --- Bounding boxes -----------------------------------------------------------
struct LayoutBox {
    double xmin{0.0};
    double xmax{0.0};
    double ymin{0.0};
    double ymax{0.0};

    [[nodiscard]] double width() const noexcept { return xmax - xmin; }
    [[nodiscard]] double height() const noexcept { return ymax - ymin; }
    [[nodiscard]] double center_x() const noexcept { return 0.5 * (xmin + xmax); }
    [[nodiscard]] double center_y() const noexcept { return 0.5 * (ymin + ymax); }
};

// Smallest axis-aligned box containing both inputs.
[[nodiscard]] LayoutBox union_box(const LayoutBox& a, const LayoutBox& b) noexcept;

// Inclusive point containment test with tolerance `eps`.
[[nodiscard]] bool box_contains_point(const LayoutBox& box, double x, double y,
                                      double eps = 1e-9) noexcept;

// True when `inner` lies completely inside `outer` (within tolerance `eps`).
[[nodiscard]] bool box_contains(const LayoutBox& outer, const LayoutBox& inner,
                                double eps = 1e-9) noexcept;

// --- UTF-8 helpers ---------------------------------------------------------------
// Decodes UTF-8 into Unicode scalar values.  Invalid bytes / sequences yield
// U+FFFD; the function never throws and always advances.
void decode_utf8(std::string_view text, std::vector<char32_t>& out);

// Encodes one scalar value as UTF-8; out-of-range values yield U+FFFD.
[[nodiscard]] std::string encode_utf8(char32_t code_point);

// --- Font metrics ---------------------------------------------------------------
// Vertical metrics are positive magnitudes in em (1.0 == font size):
// `ascent_em` above the baseline, `descent_em` below it.
struct GlyphMetric {
    double advance_em{0.556};
    double ascent_em{0.75};
    double descent_em{0.25};
};

// Plug-in metric provider.  A Qt/FreeType-backed implementation can be supplied
// by the renderer; the layout engine itself never touches a font engine.
class FontMetrics {
public:
    virtual ~FontMetrics() = default;

    // Metrics for `code_point` in the style's typeface/family.  For a
    // Symbol-family typeface `code_point` is the ANSI glyph code (32..255).
    [[nodiscard]] virtual GlyphMetric glyph(char32_t code_point,
                                            const MathTextStyle& style) const = 0;

    // Extra spacing inserted between baselines, in em of the base font size.
    [[nodiscard]] virtual double line_gap_em() const { return 0.2; }
};

// Process-wide deterministic metrics used when no provider is supplied.
[[nodiscard]] const FontMetrics& default_font_metrics() noexcept;

// --- Layout output --------------------------------------------------------------
struct GlyphPlacement {
    char32_t code_point{0};       // Unicode scalar, or ANSI code for Symbol-family glyphs
    std::string utf8;             // UTF-8 spelling of code_point
    MathTextStyle style;          // effective text properties for this glyph
    double x{0.0};                // glyph origin (left edge of the advance box)
    double y{0.0};                // baseline y
    double advance{0.0};          // advance width in layout units
    double ascent{0.0};           // extent above the baseline
    double descent{0.0};          // extent below the baseline
    std::size_t line{0};          // index into MathTextLayout::lines
    int field_index{-1};          // template string field index, -1 outside templates
    bool main_symbol{false};      // true for a template's main symbol glyph

    [[nodiscard]] LayoutBox bbox() const noexcept {
        return LayoutBox{x, x + advance, y - descent, y + ascent};
    }
};

enum class SegmentKind : uint8_t {
    Underline = 0,      // \ul rule under a glyph run
    Strikethrough = 1,  // \strike rule through a glyph run
    TemplateLine = 2    // structural line of a .LBT template
};

// A straight rule.  `thickness` is the stroke width; LineSegment::bbox()
// expands the geometric extent by half the stroke width in every direction.
struct LineSegment {
    SegmentKind kind{SegmentKind::Underline};
    double x1{0.0};
    double y1{0.0};
    double x2{0.0};
    double y2{0.0};
    double thickness{0.0};
    core::ColorRGBA color{0, 0, 0, 255};
    uint8_t extend_mode{0};       // LbtExtendMode (TemplateLine only, informational)

    [[nodiscard]] LayoutBox bbox() const noexcept;
};

struct MathTextLine {
    std::size_t first_glyph{0};   // index into MathTextLayout::glyphs
    std::size_t glyph_count{0};
    double baseline_y{0.0};
    double ascent{0.0};           // max(base font ascent, glyph ascents on this line)
    double descent{0.0};          // max(base font descent, glyph descents on this line)
    double xmin{0.0};             // horizontal glyph extent (0, 0 for an empty line)
    double xmax{0.0};
    LayoutBox bbox;               // {xmin, xmax, baseline_y - descent, baseline_y + ascent}
};

struct MathTextLayout {
    std::vector<GlyphPlacement> glyphs;
    std::vector<MathTextLine> lines;          // always at least one line
    std::vector<LineSegment> decorations;     // underline / strikethrough rules
    LayoutBox bbox;                           // union of glyph boxes and decorations
    double width{0.0};
    double height{0.0};

    [[nodiscard]] bool empty() const noexcept {
        return glyphs.empty() && decorations.empty();
    }
};

struct MathTextLayoutOptions {
    double font_size_pt{10.0};             // base font size of the text block
    MathTextStyle base_style{};            // default text properties (size_scale ~1)
    const FontMetrics* metrics{nullptr};   // nullptr => default_font_metrics()
    double line_spacing{1.0};              // multiplier on (ascent + descent + gap)
    uint8_t h_align{0};                    // 0=Left, 1=Center, 2=Right
    uint8_t v_align{1};                    // 0=Top, 1=Baseline, 2=Bottom, 3=Center
    // Replacement text for \date, \time and \dt("...").  When empty the
    // placeholders "0000-00-00", "00:00:00" and the raw \dt format string are
    // used, keeping layout deterministic until T-015's date/time engine is
    // wired in by the caller.
    std::function<std::string(const MathTextToken&)> date_time_text;
};

// Lays out a parsed document.  Never throws.
[[nodiscard]] MathTextLayout layout_mathtext(const MathTextDoc& doc,
                                             const MathTextLayoutOptions& options = {});

// Parses `src` (total, see parse_mathtext) and lays it out.  Never throws.
[[nodiscard]] MathTextLayout layout_mathtext(std::string_view src,
                                             const MathTextLayoutOptions& options = {});

// Translates every glyph, line, decoration and the bounding box by (dx, dy).
void translate_layout(MathTextLayout& layout, double dx, double dy) noexcept;

}  // namespace gs::mathtext
