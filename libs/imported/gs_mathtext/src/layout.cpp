// =============================================================================
//  gs_mathtext/layout.cpp — Math-Text glyph layout engine (Task T-013).
//
//  Walks the token list produced by parser.cpp through MathTextStateMachine,
//  advancing a pen across the line, emitting GlyphPlacement records with
//  accurate typographic bounding boxes, decoration rules (underline /
//  strikethrough) and one MathTextLine per \n-delimited line.  Deterministic
//  built-in metrics are used unless a FontMetrics provider is supplied.
// =============================================================================

#include "layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gs::mathtext {
namespace {

// --- Built-in metric tables (AFM widths per 1000 units, codes 32..126) --------
constexpr std::array<uint16_t, 95> kHelveticaWidths = {
    // 32 ' ' .. 47 '/'
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    // 48 '0' .. 57 '9'
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556,
    // 58 ':' .. 64 '@'
    278, 278, 584, 584, 584, 556, 1015,
    // 65 'A' .. 90 'Z'
    667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667,
    778, 722, 667, 611, 722, 667, 944, 667, 667, 611,
    // 91 '[' .. 96 '`'
    278, 278, 278, 469, 556, 333,
    // 97 'a' .. 122 'z'
    556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556,
    556, 333, 500, 278, 556, 500, 722, 500, 500, 500,
    // 123 '{' .. 126 '~'
    334, 260, 334, 584
};

constexpr std::array<uint16_t, 95> kSymbolWidths = {
    // 32 ' ' .. 47 '/'
    250, 333, 713, 500, 549, 833, 778, 439, 333, 333, 500, 549, 250, 549, 250, 278,
    // 48 '0' .. 57 '9'
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500,
    // 58 ':' .. 64 '@'
    278, 278, 549, 549, 549, 444, 549,
    // 65 'A' .. 90 'Z'
    722, 667, 722, 612, 611, 763, 603, 722, 333, 631, 722, 686, 889, 722, 722, 768,
    741, 556, 592, 611, 690, 439, 768, 645, 795, 611,
    // 91 '[' .. 96 '`'
    333, 863, 333, 658, 500, 500,
    // 97 'a' .. 122 'z'
    631, 549, 549, 494, 439, 521, 411, 603, 329, 603, 549, 549, 576, 521, 549, 549,
    521, 549, 603, 439, 576, 713, 686, 493, 686, 494,
    // 123 '{' .. 126 '~'
    480, 200, 480, 549
};

[[nodiscard]] bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

// Symbol-family typefaces address glyphs by ANSI code (32..255) and use the
// Symbol metric table instead of the text metric table.
[[nodiscard]] bool is_symbol_family(std::string_view family) noexcept {
    return ascii_iequals(family, "Symbol") || ascii_iequals(family, "MSI Default Symbols");
}

[[nodiscard]] bool is_wide_code_point(char32_t cp) noexcept {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6);
}

class DefaultFontMetrics final : public FontMetrics {
public:
    [[nodiscard]] GlyphMetric glyph(char32_t code_point, const MathTextStyle& style) const override {
        GlyphMetric m;
        if (is_symbol_family(style.font_family)) {
            m.ascent_em = 0.75;
            m.descent_em = 0.25;
            if (code_point >= 32 && code_point <= 126) {
                m.advance_em = static_cast<double>(kSymbolWidths[code_point - 32]) / 1000.0;
            } else if (code_point < 32) {
                m.advance_em = 0.0;
            } else {
                m.advance_em = 0.667;
            }
            return m;
        }
        m.ascent_em = 0.718;
        m.descent_em = 0.207;
        if (code_point >= 32 && code_point <= 126) {
            m.advance_em = static_cast<double>(kHelveticaWidths[code_point - 32]) / 1000.0;
        } else if (code_point < 32) {
            m.advance_em = 0.0;
        } else if (is_wide_code_point(code_point)) {
            m.advance_em = 1.0;
        } else {
            m.advance_em = 0.556;
        }
        return m;
    }

    [[nodiscard]] double line_gap_em() const override { return 0.2; }
};

[[nodiscard]] bool same_color(const core::ColorRGBA& a, const core::ColorRGBA& b) noexcept {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

}  // namespace

// --- Bounding boxes -----------------------------------------------------------
LayoutBox union_box(const LayoutBox& a, const LayoutBox& b) noexcept {
    return LayoutBox{std::min(a.xmin, b.xmin), std::max(a.xmax, b.xmax),
                     std::min(a.ymin, b.ymin), std::max(a.ymax, b.ymax)};
}

bool box_contains_point(const LayoutBox& box, double x, double y, double eps) noexcept {
    return x >= box.xmin - eps && x <= box.xmax + eps && y >= box.ymin - eps && y <= box.ymax + eps;
}

bool box_contains(const LayoutBox& outer, const LayoutBox& inner, double eps) noexcept {
    return inner.xmin >= outer.xmin - eps && inner.xmax <= outer.xmax + eps &&
           inner.ymin >= outer.ymin - eps && inner.ymax <= outer.ymax + eps;
}

// --- UTF-8 --------------------------------------------------------------------
void decode_utf8(std::string_view text, std::vector<char32_t>& out) {
    out.clear();
    out.reserve(text.size());
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char32_t>(c));
            ++i;
            continue;
        }
        char32_t cp = 0;
        std::size_t len = 0;
        char32_t min_cp = 0;
        if ((c & 0xE0) == 0xC0) {
            cp = static_cast<char32_t>(c & 0x1F);
            len = 2;
            min_cp = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            cp = static_cast<char32_t>(c & 0x0F);
            len = 3;
            min_cp = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            cp = static_cast<char32_t>(c & 0x07);
            len = 4;
            min_cp = 0x10000;
        } else {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        if (i + len > n) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        bool valid = true;
        for (std::size_t k = 1; k < len; ++k) {
            const auto cc = static_cast<unsigned char>(text[i + k]);
            if ((cc & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            cp = (cp << 6) | static_cast<char32_t>(cc & 0x3F);
        }
        if (!valid || cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        out.push_back(cp);
        i += len;
    }
}

std::string encode_utf8(char32_t code_point) {
    if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
        code_point = 0xFFFD;
    }
    std::string out;
    if (code_point < 0x80) {
        out.push_back(static_cast<char>(code_point));
    } else if (code_point < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
        out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else if (code_point < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
    return out;
}

// --- Default metrics ------------------------------------------------------------
const FontMetrics& default_font_metrics() noexcept {
    static const DefaultFontMetrics instance;
    return instance;
}

// --- LineSegment ----------------------------------------------------------------
LayoutBox LineSegment::bbox() const noexcept {
    const double half = 0.5 * std::abs(thickness);
    return LayoutBox{std::min(x1, x2) - half, std::max(x1, x2) + half,
                     std::min(y1, y2) - half, std::max(y1, y2) + half};
}

// --- Layout ---------------------------------------------------------------------
MathTextLayout layout_mathtext(const MathTextDoc& doc, const MathTextLayoutOptions& options) {
    MathTextLayout out;
    const FontMetrics& fm = options.metrics != nullptr ? *options.metrics : default_font_metrics();
    const double base_size = options.font_size_pt > 0.0 ? options.font_size_pt : 10.0;
    const double spacing = std::max(0.0, options.line_spacing);
    const double gap = std::max(0.0, fm.line_gap_em()) * base_size;

    const MathTextStyle base_style = options.base_style;
    const double base_scale = base_style.size_scale > 0.0 ? base_style.size_scale : 1.0;
    const GlyphMetric base_ref = fm.glyph(U'x', base_style);
    const double base_ascent = base_ref.ascent_em * base_size * base_scale;
    const double base_descent = base_ref.descent_em * base_size * base_scale;

    MathTextStateMachine sm(base_style);
    std::array<double, kMathTextMaxPositions> saved_x{};
    std::array<bool, kMathTextMaxPositions> saved_x_valid{};

    std::size_t line_first = 0;
    double line_y = 0.0;
    double pen_x = 0.0;
    std::vector<char32_t> cps;

    // --- decorations -----------------------------------------------------------
    std::size_t last_deco_line = static_cast<std::size_t>(-1);
    auto add_deco = [&](SegmentKind kind, std::size_t line_idx, double x1, double x2, double y,
                        double thickness, const core::ColorRGBA& color) {
        if (!(x2 > x1)) return;
        if (!out.decorations.empty() && last_deco_line == line_idx) {
            LineSegment& last = out.decorations.back();
            if (last.kind == kind && last.y1 == y && last.x2 == x1 &&
                last.thickness == thickness && same_color(last.color, color)) {
                last.x2 = x2;
                return;
            }
        }
        LineSegment seg;
        seg.kind = kind;
        seg.x1 = x1;
        seg.y1 = y;
        seg.x2 = x2;
        seg.y2 = y;
        seg.thickness = thickness;
        seg.color = color;
        out.decorations.push_back(seg);
        last_deco_line = line_idx;
    };

    // --- glyph emission ----------------------------------------------------------
    auto emit_codepoint = [&](char32_t cp) {
        const MathTextStyle& style = sm.state().style;
        const double size = base_size * style.size_scale;
        if (!(size > 0.0)) return;
        const GlyphMetric m = fm.glyph(cp, style);

        GlyphPlacement g;
        g.code_point = cp;
        g.utf8 = encode_utf8(cp);
        g.style = style;
        g.x = pen_x;
        g.y = line_y + sm.state().baseline_shift * base_size;
        g.advance = m.advance_em * size;
        g.ascent = m.ascent_em * size;
        g.descent = m.descent_em * size;
        g.line = out.lines.size();
        out.glyphs.push_back(g);
        const double x0 = pen_x;
        pen_x += g.advance;
        const std::size_t line_idx = g.line;
        const double gy = g.y;
        if (style.underline) {
            add_deco(SegmentKind::Underline, line_idx, x0, pen_x, gy - 0.10 * size,
                     std::max(0.5, 0.06 * size), style.color);
        }
        if (style.strike) {
            add_deco(SegmentKind::Strikethrough, line_idx, x0, pen_x, gy + 0.30 * size,
                     std::max(0.5, 0.05 * size), style.color);
        }
    };

    auto emit_text = [&](std::string_view text) {
        decode_utf8(text, cps);
        for (const char32_t cp : cps) emit_codepoint(cp);
    };

    // --- line finalisation -------------------------------------------------------
    auto finalize_line = [&]() {
        MathTextLine ln;
        ln.first_glyph = line_first;
        ln.glyph_count = out.glyphs.size() - line_first;
        ln.baseline_y = line_y;
        ln.ascent = base_ascent;
        ln.descent = base_descent;
        bool any = false;
        double xmin = 0.0;
        double xmax = 0.0;
        double ymin = line_y - ln.descent;
        double ymax = line_y + ln.ascent;
        for (std::size_t i = ln.first_glyph; i < ln.first_glyph + ln.glyph_count; ++i) {
            const GlyphPlacement& g = out.glyphs[i];
            const LayoutBox gb = g.bbox();
            ln.ascent = std::max(ln.ascent, g.y + g.ascent - line_y);
            ln.descent = std::max(ln.descent, line_y - (g.y - g.descent));
            ymin = std::min(ymin, gb.ymin);
            ymax = std::max(ymax, gb.ymax);
            if (!any) {
                xmin = gb.xmin;
                xmax = gb.xmax;
                any = true;
            } else {
                xmin = std::min(xmin, gb.xmin);
                xmax = std::max(xmax, gb.xmax);
            }
        }
        ln.xmin = any ? xmin : 0.0;
        ln.xmax = any ? xmax : 0.0;
        if (!any) {
            ymin = line_y - ln.descent;
            ymax = line_y + ln.ascent;
        }
        ln.bbox = LayoutBox{ln.xmin, ln.xmax, ymin, ymax};
        out.lines.push_back(ln);
        // The next line starts below the taller of the base line box and the
        // measured line box, plus the font's line gap, scaled by line_spacing.
        const double line_height =
            std::max(ln.ascent + ln.descent, base_ascent + base_descent) + gap;
        return line_height * spacing;
    };

    // --- token walk -----------------------------------------------------------------
    for (const MathTextToken& token : doc.tokens) {
        switch (token.kind) {
            case MathTextKind::Text:
                emit_text(token.text);
                break;
            case MathTextKind::AnsiChar:
                emit_codepoint(static_cast<char32_t>(token.value));
                break;
            case MathTextKind::Date: {
                const std::string s = options.date_time_text
                                          ? options.date_time_text(token)
                                          : std::string("0000-00-00");
                emit_text(s);
                break;
            }
            case MathTextKind::Time: {
                const std::string s = options.date_time_text
                                          ? options.date_time_text(token)
                                          : std::string("00:00:00");
                emit_text(s);
                break;
            }
            case MathTextKind::DateTime: {
                const std::string s = options.date_time_text
                                          ? options.date_time_text(token)
                                          : token.text;
                emit_text(s);
                break;
            }
            case MathTextKind::NewLine: {
                const double step = finalize_line();
                line_y -= step;
                line_first = out.glyphs.size();
                // Reset line-local positioning (baseline shift and \sp/\rp slots)
                // while preserving active text styles and open {...} scopes.
                sm.reset_line_position();
                pen_x = 0.0;
                saved_x.fill(0.0);
                saved_x_valid.fill(false);
                last_deco_line = static_cast<std::size_t>(-1);
                break;
            }
            case MathTextKind::SavePosition: {
                const int idx = token.value - 1;
                if (idx >= 0 && idx < static_cast<int>(kMathTextMaxPositions)) {
                    saved_x[static_cast<std::size_t>(idx)] = pen_x;
                    saved_x_valid[static_cast<std::size_t>(idx)] = true;
                }
                sm.apply(token);
                break;
            }
            case MathTextKind::RestorePosition: {
                const int idx = token.value - 1;
                if (idx >= 0 && idx < static_cast<int>(kMathTextMaxPositions)) {
                    // \rp without a prior \sp returns to the line's starting position.
                    pen_x = saved_x_valid[static_cast<std::size_t>(idx)]
                                ? saved_x[static_cast<std::size_t>(idx)]
                                : 0.0;
                }
                sm.apply(token);
                break;
            }
            case MathTextKind::Error:
                // Malformed instruction: nothing is rendered for it.
                break;
            default:
                // Style / colour / scope / baseline instructions update the state.
                sm.apply(token);
                break;
        }
    }
    (void)finalize_line();

    // --- overall bounding box ---------------------------------------------------------
    bool any_box = false;
    LayoutBox bbox{0.0, 0.0, 0.0, 0.0};
    for (const GlyphPlacement& g : out.glyphs) {
        const LayoutBox gb = g.bbox();
        bbox = any_box ? union_box(bbox, gb) : gb;
        any_box = true;
    }
    for (const LineSegment& seg : out.decorations) {
        const LayoutBox sb = seg.bbox();
        bbox = any_box ? union_box(bbox, sb) : sb;
        any_box = true;
    }

    // Horizontal / vertical alignment: move the reference point (0, 0).
    // FontStyle encoding — h: 0=Left, 1=Center, 2=Right;
    // v: 0=Top, 1=Baseline, 2=Bottom, 3=Center.
    if (any_box) {
        double dx = -bbox.xmin;
        double dy = 0.0;
        switch (options.h_align) {
            case 1: dx = -bbox.center_x(); break;
            case 2: dx = -bbox.xmax; break;
            default: break;
        }
        switch (options.v_align) {
            case 0: dy = -bbox.ymax; break;
            case 2: dy = -bbox.ymin; break;
            case 3: dy = -bbox.center_y(); break;
            default: dy = 0.0; break;
        }
        translate_layout(out, dx, dy);
        bbox.xmin += dx;
        bbox.xmax += dx;
        bbox.ymin += dy;
        bbox.ymax += dy;
    }

    out.bbox = bbox;
    out.width = bbox.width();
    out.height = bbox.height();
    return out;
}

MathTextLayout layout_mathtext(std::string_view src, const MathTextLayoutOptions& options) {
    return layout_mathtext(parse_mathtext(src), options);
}

void translate_layout(MathTextLayout& layout, double dx, double dy) noexcept {
    if (dx == 0.0 && dy == 0.0) return;
    for (GlyphPlacement& g : layout.glyphs) {
        g.x += dx;
        g.y += dy;
    }
    for (MathTextLine& ln : layout.lines) {
        ln.baseline_y += dy;
        ln.bbox.xmin += dx;
        ln.bbox.xmax += dx;
        ln.bbox.ymin += dy;
        ln.bbox.ymax += dy;
    }
    for (LineSegment& seg : layout.decorations) {
        seg.x1 += dx;
        seg.y1 += dy;
        seg.x2 += dx;
        seg.y2 += dy;
    }
    layout.bbox.xmin += dx;
    layout.bbox.xmax += dx;
    layout.bbox.ymin += dy;
    layout.bbox.ymax += dy;
}

}  // namespace gs::mathtext
