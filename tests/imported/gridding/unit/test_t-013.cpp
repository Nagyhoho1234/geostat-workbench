// =============================================================================
//  tests/unit/test_t-013.cpp — Math-Text glyph layout engine & .LBT nestable
//  template layout (Task T-013, Spec App. B & Ch. 28, Doc 04 §5.6).
// =============================================================================

#include "layout.hpp"
#include "parser.hpp"
#include "templates.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using Catch::Approx;
using namespace gs::mathtext;

TEST_CASE("T-013 superscript, subscript, baseline shift and font scaling", "[t013][layout]") {
    // App. B: braces restore text properties only; \dn50 explicitly returns to baseline.
    auto layout = layout_mathtext(R"(x\up50{\fs70 2}\dn50+y\dn25{\fs70 i})");
    REQUIRE(layout.glyphs.size() == 5);
    REQUIRE(layout.lines.size() == 1);

    const auto& gx = layout.glyphs[0];
    const auto& g2 = layout.glyphs[1];
    const auto& gplus = layout.glyphs[2];
    const auto& gy = layout.glyphs[3];
    const auto& gi = layout.glyphs[4];

    REQUIRE(gx.utf8 == "x");
    REQUIRE(g2.utf8 == "2");
    REQUIRE(gplus.utf8 == "+");
    REQUIRE(gy.utf8 == "y");
    REQUIRE(gi.utf8 == "i");

    // Superscript sits above baseline; \dn50 returns '+' to baseline 0; subscript sits below
    REQUIRE(gx.y == Approx(0.0));
    REQUIRE(g2.y > gx.y + 1.0);
    REQUIRE(gplus.y == Approx(0.0));
    REQUIRE(gy.y == Approx(0.0));
    REQUIRE(gi.y < gy.y - 0.5);

    // Verify App. B rule: braces preserve baseline shift while restoring font scale
    auto persist = layout_mathtext(R"(x\up50{\fs70 2}+)");
    REQUIRE(persist.glyphs.size() == 3);
    REQUIRE(persist.glyphs[1].y == Approx(5.0));
    REQUIRE(persist.glyphs[2].y == Approx(5.0));
    REQUIRE(persist.glyphs[2].style.size_scale == Approx(1.0));

    // Font scaling inside braces applies only to '2' and 'i', not '+'
    REQUIRE(g2.style.size_scale == Approx(0.7));
    REQUIRE(gplus.style.size_scale == Approx(1.0));
    REQUIRE(gi.style.size_scale == Approx(0.7));

    // Monotonic x advances
    REQUIRE(g2.x > gx.x);
    REQUIRE(gplus.x > g2.x);
    REQUIRE(gy.x > gplus.x);
    REQUIRE(gi.x > gy.x);

    // Overall bbox strictly contains every glyph box
    for (const auto& g : layout.glyphs) {
        REQUIRE(box_contains(layout.bbox, g.bbox()));
    }
    REQUIRE(layout.width > 0.0);
    REQUIRE(layout.height > 0.0);
}

TEST_CASE("T-013 save/restore pen position (\\sp / \\rp) for stacked limits", "[t013][layout]") {
    // Save pen before superscript 'n', restore pen to place subscript 'i=0' directly below it
    auto layout = layout_mathtext(R"(S\sp1\up60{\fs65 n}\rp1\dn40{\fs65 i})");
    REQUIRE(layout.glyphs.size() == 3);
    const auto& gs = layout.glyphs[0];
    const auto& gn = layout.glyphs[1];
    const auto& gi = layout.glyphs[2];

    REQUIRE(gs.utf8 == "S");
    REQUIRE(gn.utf8 == "n");
    REQUIRE(gi.utf8 == "i");

    // Both limits start at the exact same horizontal x saved after 'S'
    REQUIRE(gn.x == Approx(gs.x + gs.advance));
    REQUIRE(gi.x == Approx(gn.x));
    REQUIRE(gn.y > 0.0);
    REQUIRE(gi.y < 0.0);
    REQUIRE(box_contains(layout.bbox, gn.bbox()));
    REQUIRE(box_contains(layout.bbox, gi.bbox()));
}

TEST_CASE("T-013 multi-line layout, underline/strikethrough and alignments", "[t013][layout]") {
    auto layout = layout_mathtext(R"(\ul{Hello}\n\strike{World})");
    REQUIRE(layout.lines.size() == 2);
    REQUIRE(layout.lines[1].baseline_y < layout.lines[0].baseline_y);

    bool has_ul = false;
    bool has_strike = false;
    for (const auto& seg : layout.decorations) {
        if (seg.kind == SegmentKind::Underline) has_ul = true;
        if (seg.kind == SegmentKind::Strikethrough) has_strike = true;
        REQUIRE(box_contains(layout.bbox, seg.bbox()));
    }
    REQUIRE(has_ul);
    REQUIRE(has_strike);

    // Center alignment places bbox centered horizontally around x = 0
    MathTextLayoutOptions opts;
    opts.h_align = 1;  // Center
    opts.v_align = 3;  // Center
    auto centered = layout_mathtext("Centered", opts);
    REQUIRE(centered.bbox.center_x() == Approx(0.0).margin(1e-6));
    REQUIRE(centered.bbox.center_y() == Approx(0.0).margin(1e-6));

    // Right/Top alignment places xmax == 0 and ymax == 0
    opts.h_align = 2;  // Right
    opts.v_align = 0;  // Top
    auto rt = layout_mathtext("RightTop", opts);
    REQUIRE(rt.bbox.xmax == Approx(0.0).margin(1e-6));
    REQUIRE(rt.bbox.ymax == Approx(0.0).margin(1e-6));
}

TEST_CASE("T-013 newline preserves active text styles and scopes while resetting baseline",
          "[t013][layout][f01]") {
    // Active bold + open scope persist across \n; closing brace restores base style.
    auto styled = layout_mathtext(R"({\b \red A\nB}C)");
    REQUIRE(styled.lines.size() == 2);
    REQUIRE(styled.glyphs.size() == 3);
    REQUIRE(styled.glyphs[0].utf8 == "A");
    REQUIRE(styled.glyphs[1].utf8 == "B");
    REQUIRE(styled.glyphs[2].utf8 == "C");
    REQUIRE(styled.glyphs[0].style.bold);
    REQUIRE(styled.glyphs[1].style.bold);
    REQUIRE(styled.glyphs[1].style.color.r == 255);
    REQUIRE_FALSE(styled.glyphs[2].style.bold);
    REQUIRE(styled.glyphs[2].style.color.r == 0);

    // Line-local baseline shift resets on \n (App. B stacked fraction example).
    auto frac = layout_mathtext(R"(a\dn25 {\fs75 c} \n ___ \n b\dn25 {\fs75 c})");
    REQUIRE(frac.lines.size() == 3);
    // First glyph on line 1 ('_') sits directly on line 1's baseline (shift == 0).
    const auto& line1_first = frac.glyphs[frac.lines[1].first_glyph];
    REQUIRE(line1_first.y == Approx(frac.lines[1].baseline_y).margin(1e-9));
    // First glyph on line 2 ('b') also sits on line 2's baseline.
    const auto& line2_first = frac.glyphs[frac.lines[2].first_glyph];
    REQUIRE(line2_first.y == Approx(frac.lines[2].baseline_y).margin(1e-9));
}

TEST_CASE("T-013 .lbt.json roundtrip and nested template (division inside square root)",
          "[t013][templates]") {
    // Ch. 28 canonical example: Fraction nested inside Square Root with Extend-Right vinculum
    const std::string raw_json = R"({
      "templates": [
        {
          "name": "fraction",
          "main_symbol_font": "MSI Default Symbols",
          "main_symbol_index": 0,
          "strings": [
            { "text": "a+b", "x": 10.0, "y": 8.0, "font": "Arial", "font_size_pt": 10.0, "align": 1 },
            { "text": "c+d", "x": 10.0, "y": -8.0, "font": "Arial", "font_size_pt": 10.0, "align": 1 }
          ],
          "lines": [
            { "x1": 0.0, "y1": 0.0, "x2": 10.0, "y2": 0.0, "extend_mode": "right", "thickness": 0.6 }
          ]
        },
        {
          "name": "sqrt_frac",
          "main_symbol_font": "Symbol",
          "main_symbol_index": 182,
          "strings": [
            { "text": "", "x": 12.0, "y": 2.0, "template": "fraction", "sub_x": 2.0, "sub_y": 0.0 }
          ],
          "lines": [
            { "x1": 10.0, "y1": 16.0, "x2": 15.0, "y2": 16.0, "extend_mode": "right", "thickness": 0.8 }
          ]
        }
      ]
    })";

    auto parsed = parse_lbt_json(raw_json);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->templates.size() == 2);
    REQUIRE(parsed->find("fraction") != nullptr);
    REQUIRE(parsed->find("sqrt_frac") != nullptr);

    // Serialize -> re-parse round-trip
    const std::string dumped = serialize_lbt_json(*parsed);
    auto reparsed = parse_lbt_json(dumped);
    REQUIRE(reparsed.has_value());
    REQUIRE(reparsed->templates.size() == 2);
    REQUIRE(reparsed->find("sqrt_frac")->strings[0].template_name == "fraction");
    REQUIRE(reparsed->find("sqrt_frac")->lines[0].extend_mode == LbtExtendMode::Right);

    // Lay out nested template: division inside square root
    auto laid = layout_template(*reparsed, "sqrt_frac");
    REQUIRE(laid.has_value());
    REQUIRE_FALSE(laid->truncated);
    REQUIRE(laid->main_symbol_glyphs.size() == 1);
    REQUIRE(laid->fields.size() == 1);
    REQUIRE(laid->fields[0].template_name == "fraction");
    // 1 main symbol + 3 glyphs ("a+b") + 3 glyphs ("c+d") = 7 glyphs
    REQUIRE(laid->text.glyphs.size() == 7);
    // 2 template lines (nested fraction bar + outer sqrt overbar)
    REQUIRE(laid->text.decorations.size() == 2);

    // Outer sqrt overbar extends right to at least cover the nested fraction's right edge
    const auto& outer_bar = laid->text.decorations.back();
    REQUIRE(outer_bar.kind == SegmentKind::TemplateLine);
    REQUIRE(outer_bar.x2 >= laid->fields[0].bbox.xmax - 1e-6);

    // Bounding box contains every glyph and every template line
    for (const auto& g : laid->text.glyphs) {
        REQUIRE(box_contains(laid->bbox, g.bbox()));
    }
    for (const auto& seg : laid->text.decorations) {
        REQUIRE(box_contains(laid->bbox, seg.bbox()));
    }
    REQUIRE(box_contains(laid->bbox, laid->fields[0].bbox));
}

TEST_CASE("T-013 nested template cycle guard and error handling", "[t013][templates]") {
    LbtLibrary lib;
    LbtTemplate a;
    a.name = "loop_a";
    LbtStringField fa;
    fa.text = "A";
    fa.template_name = "loop_b";
    fa.x = 5.0;
    a.strings.push_back(fa);

    LbtTemplate b;
    b.name = "loop_b";
    LbtStringField fb;
    fb.text = "B";
    fb.template_name = "loop_a";
    fb.x = 5.0;
    b.strings.push_back(fb);

    lib.templates.push_back(a);
    lib.templates.push_back(b);

    TemplateLayoutOptions opts;
    opts.max_depth = 4;
    auto res = layout_template(lib, "loop_a", opts);
    REQUIRE(res.has_value());
    REQUIRE(res->truncated);
    REQUIRE(res->text.glyphs.size() == 5);  // depth 0, 1, 2, 3, 4

    // Missing root template returns InvalidArgument
    auto missing = layout_template(lib, "nonexistent");
    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error().code == gs::core::ErrorCode::InvalidArgument);

    // Malformed JSON returns ParseError
    auto bad_json = parse_lbt_json("{invalid json");
    REQUIRE_FALSE(bad_json.has_value());
    REQUIRE(bad_json.error().code == gs::core::ErrorCode::ParseError);
}
