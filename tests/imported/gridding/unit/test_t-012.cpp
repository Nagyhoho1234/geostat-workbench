// =============================================================================
//  tests/unit/test_t-012.cpp — Appendix B Math-Text parser / serializer tests
//  (Task T-012, WS-01B).
//
//  Verification gate:
//    * Round-trips all App. B examples (lossless parse -> serialize)
//    * `{}` scoping preserves baseline & \sp1..20 / \rp1..20
// =============================================================================

#include "../../libs/gs_mathtext/src/parser.hpp"
#include "../../libs/gs_mathtext/src/serializer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>

using namespace gs::mathtext;

namespace {

bool near(double a, double b, double eps = 1e-9) { return std::abs(a - b) <= eps; }

std::vector<MathTextKind> kinds(const MathTextDoc& d) {
    std::vector<MathTextKind> out;
    for (const auto& t : d.tokens) out.push_back(t.kind);
    return out;
}

const MathTextToken& nth(const MathTextDoc& d, std::size_t i) { return d.tokens.at(i); }

// Every example row from Appendix B, transcribed verbatim.
std::vector<std::string_view> app_b_examples() {
    return {
        "CO\\dn50 2",
        "x\\up50 2",
        "\\sp1 {\\fs200 \\f\"Symbol\" \\a229 \\sp2 }{\\rp1 \\dn90 \\fs75 i=1\\rp1 \\up220 n}\\rp2 \\up25 X\\dn50 {\\fs75 i}\\up50 Y\\dn50 {\\fs75 i}\\up50 = S{\\dn50 {\\fs75 XY}\\up50 }",
        "{\\i Avogadro} Constant = 6.022 x 10{\\up50 {\\fs75 23}\\dn50 }",
        "{\\f\"Symbol\" \\a209 }{\\up50 {\\fs50 2}\\dn50 } {\\f\"Symbol\" \\a102 } = {\\f\"Symbol\" \\a182 } {\\up50 {\\fs50 2}\\dn50 }{\\f\"Symbol\" \\a102 }/ {\\f\"Symbol\" \\a182 }x{\\up50 {\\fs50 2}\\dn50 } + {\\f\"Symbol\" \\a182 }{\\up50 {\\fs50 2}\\dn50 }{\\f\"Symbol\" \\a102 }/{\\f\"Symbol\" \\a182 }y {\\up50 {\\fs50 2}\\dn50 }",
        "{\\fs200 N}\\sp1 \\up100 \\fs75 5 \\rp1 \\dn50 1",
        "sin{\\up50 {\\fs50 2}\\dn50 }(X) + cos{\\up50 {\\fs50 2}\\dn50 }(X) = 1",
        "104\\f\"Symbol\" \\a176 \\f\"Arial\" 37'",
        "a\\dn25 {\\fs75 c} \\n ___ \\n b\\dn25 {\\fs75 c}",
        "{\\f\"Symbol\" d}\\up50 {\\fs75 234}\\dn50 U",
    };
}

}  // namespace

// ----------------------------------------------------------------------------
//  Round trips
// ----------------------------------------------------------------------------
TEST_CASE("All App. B examples round-trip losslessly", "[t012][roundtrip]") {
    for (std::string_view ex : app_b_examples()) {
        const MathTextDoc doc = parse_mathtext(ex);
        INFO("example: " << ex);
        REQUIRE(doc.ok());
        REQUIRE(serialize_mathtext(doc) == ex);
        // Parsing is idempotent on the token stream.
        const MathTextDoc again = parse_mathtext(serialize_mathtext(doc));
        REQUIRE(again.tokens.size() == doc.tokens.size());
        REQUIRE(serialize_mathtext(again) == ex);
    }
}

TEST_CASE("Empty and plain text inputs", "[t012][roundtrip]") {
    const MathTextDoc empty = parse_mathtext("");
    REQUIRE(empty.ok());
    REQUIRE(empty.tokens.empty());
    REQUIRE(serialize_mathtext(empty).empty());

    const MathTextDoc plain = parse_mathtext("Hello, world!");
    REQUIRE(plain.tokens.size() == 1);
    REQUIRE(plain.tokens[0].kind == MathTextKind::Text);
    REQUIRE(plain.tokens[0].text == "Hello, world!");
    REQUIRE(serialize_mathtext(plain) == "Hello, world!");
}

// ----------------------------------------------------------------------------
//  Token structure of App. B examples
// ----------------------------------------------------------------------------
TEST_CASE("Baseline examples tokenize as expected", "[t012][tokens]") {
    const auto d1 = parse_mathtext("CO\\dn50 2");
    REQUIRE(d1.ok());
    REQUIRE(kinds(d1) == std::vector<MathTextKind>{MathTextKind::Text,
                                                   MathTextKind::BaselineDown,
                                                   MathTextKind::Text});
    REQUIRE(d1.tokens[0].text == "CO");
    REQUIRE(d1.tokens[1].value == 50);
    REQUIRE(d1.tokens[1].raw == "\\dn50 ");
    REQUIRE(d1.tokens[2].text == "2");

    const auto d2 = parse_mathtext("x\\up50 2");
    REQUIRE(kinds(d2) == std::vector<MathTextKind>{MathTextKind::Text,
                                                   MathTextKind::BaselineUp,
                                                   MathTextKind::Text});
    REQUIRE(d2.tokens[1].value == 50);
}

TEST_CASE("Typeface, ANSI and multiline examples", "[t012][tokens]") {
    const auto d = parse_mathtext("104\\f\"Symbol\" \\a176 \\f\"Arial\" 37'");
    REQUIRE(d.ok());
    REQUIRE(d.tokens.size() == 5);
    REQUIRE(d.tokens[0].text == "104");
    REQUIRE(d.tokens[1].kind == MathTextKind::FontFace);
    REQUIRE(d.tokens[1].text == "Symbol");
    REQUIRE(d.tokens[2].kind == MathTextKind::AnsiChar);
    REQUIRE(d.tokens[2].value == 176);
    REQUIRE(d.tokens[3].kind == MathTextKind::FontFace);
    REQUIRE(d.tokens[3].text == "Arial");
    REQUIRE(d.tokens[4].text == "37'");

    const auto ml = parse_mathtext("a\\dn25 {\\fs75 c} \\n ___ \\n b\\dn25 {\\fs75 c}");
    REQUIRE(ml.ok());
    std::size_t newlines = 0;
    for (const auto& t : ml.tokens) {
        if (t.kind == MathTextKind::NewLine) ++newlines;
        if (t.kind == MathTextKind::Text) REQUIRE(t.text.find('\\') == std::string::npos);
    }
    REQUIRE(newlines == 2);
}

TEST_CASE("Colour instructions", "[t012][color]") {
    const auto d = parse_mathtext("\\red A\\blue B\\green C\\cyan D\\magenta E\\yellow F\\white G"
                                  "\\gray H\\black I");
    REQUIRE(d.ok());
    int named = 0;
    for (const auto& t : d.tokens) {
        if (t.kind == MathTextKind::ColorName) {
            ++named;
            REQUIRE(t.has_color);
        }
    }
    REQUIRE(named == 9);

    const auto rg = parse_mathtext("\\rgbr10 \\rgbg20 \\rgbb30 \\rgba40 ");
    REQUIRE(rg.ok());
    REQUIRE(kinds(rg) == std::vector<MathTextKind>{MathTextKind::ColorChannel,
                                                   MathTextKind::ColorChannel,
                                                   MathTextKind::ColorChannel,
                                                   MathTextKind::ColorChannel});
    REQUIRE(rg.tokens[0].text == "rgbr");
    REQUIRE(rg.tokens[0].value == 10);
    REQUIRE(rg.tokens[3].text == "rgba");
    REQUIRE(rg.tokens[3].value == 40);

    const auto rgba = parse_mathtext("\\color (12, 34, 56, 78) X");
    REQUIRE(rgba.ok());
    REQUIRE(rgba.tokens[0].kind == MathTextKind::ColorRGBA);
    REQUIRE(rgba.tokens[0].color.r == 12);
    REQUIRE(rgba.tokens[0].color.g == 34);
    REQUIRE(rgba.tokens[0].color.b == 56);
    REQUIRE(rgba.tokens[0].color.a == 78);
    REQUIRE(rgba.tokens[1].kind == MathTextKind::Text);
    REQUIRE(rgba.tokens[1].text == "X");
    REQUIRE(serialize_mathtext(rgba) == "\\color (12, 34, 56, 78) X");
}

TEST_CASE("Date, time and \\dt instructions", "[t012][datetime]") {
    const auto d = parse_mathtext("\\date \\time \\dt (\"yyyy-MM-dd\") end");
    REQUIRE(d.ok());
    REQUIRE(d.tokens.size() == 4);
    REQUIRE(d.tokens[0].kind == MathTextKind::Date);
    REQUIRE(d.tokens[1].kind == MathTextKind::Time);
    REQUIRE(d.tokens[2].kind == MathTextKind::DateTime);
    REQUIRE(d.tokens[2].text == "yyyy-MM-dd");
    REQUIRE(d.tokens[3].text == "end");
    REQUIRE(serialize_mathtext(d) == "\\date \\time \\dt (\"yyyy-MM-dd\") end");
}

TEST_CASE("Instruction names are case-insensitive", "[t012][case]") {
    const auto lower = parse_mathtext("\\fs50 \\b \\i \\red X");
    const auto mixed = parse_mathtext("\\FS50 \\B \\I \\RED X");
    REQUIRE(mixed.ok());
    REQUIRE(kinds(lower) == kinds(mixed));
    REQUIRE(nth(lower, 0).value == nth(mixed, 0).value);
    // Raw spellings are preserved per source string.
    REQUIRE(serialize_mathtext(mixed) == "\\FS50 \\B \\I \\RED X");
}

// ----------------------------------------------------------------------------
//  Escapes
// ----------------------------------------------------------------------------
TEST_CASE("Escaped backslash and braces produce literal text", "[t012][escape]") {
    const auto d = parse_mathtext("a\\\\b\\{c\\}d");
    REQUIRE(d.ok());
    REQUIRE(d.tokens.size() == 1);
    REQUIRE(d.tokens[0].kind == MathTextKind::Text);
    REQUIRE(d.tokens[0].text == "a\\b{c}d");
    REQUIRE(serialize_mathtext(d) == "a\\\\b\\{c\\}d");
}

// ----------------------------------------------------------------------------
//  Scoping: {} restores text properties, preserves baseline & \sp/\rp
// ----------------------------------------------------------------------------
TEST_CASE("Braces restore text properties at the matching close", "[t012][scope]") {
    const auto d = parse_mathtext("\\b {\\i \\fs200 x} y");
    REQUIRE(d.ok());

    MathTextStateMachine sm;
    sm.apply(d);
    // After the scope: bold kept, italic and size restored.
    REQUIRE(sm.state().style.bold);
    REQUIRE_FALSE(sm.state().style.italic);
    REQUIRE(near(sm.state().style.size_scale, 1.0));
}

TEST_CASE("Font scaling is cumulative within a scope", "[t012][scope]") {
    const auto d = parse_mathtext("\\fs50 \\fs50 x");
    MathTextStateMachine sm;
    sm.apply(d);
    REQUIRE(near(sm.state().style.size_scale, 0.25));
}

TEST_CASE("Braces do not restore baseline shift", "[t012][scope][baseline]") {
    // {\up50 x} leaves the baseline raised by 50% after the closing brace.
    const auto d = parse_mathtext("{\\up50 x} y");
    REQUIRE(d.ok());
    MathTextStateMachine sm;
    sm.apply(d);
    REQUIRE(near(sm.state().baseline_shift, 0.5));
}

TEST_CASE("Nested scopes restore only text properties", "[t012][scope][baseline]") {
    const auto d = parse_mathtext("{\\up50 {\\fs50 23}\\dn50 }");
    REQUIRE(d.ok());
    MathTextStateMachine sm;
    sm.apply(d);
    // \up50 at size 1.0 -> +0.5; {\fs50 ...} restores size to 1.0 on '}';
    // \dn50 at size 1.0 -> -0.5 => back to baseline 0.
    REQUIRE(near(sm.state().style.size_scale, 1.0));
    REQUIRE(near(sm.state().baseline_shift, 0.0));
}

TEST_CASE("App. B Avogadro example: baseline arithmetic", "[t012][scope][baseline]") {
    const auto d = parse_mathtext("{\\i Avogadro} Constant = 6.022 x 10{\\up50 {\\fs75 23}\\dn50 }");
    REQUIRE(d.ok());
    MathTextStateMachine sm;
    // "\i Avogadro" is scoped: after '}' italic is off again.
    sm.apply(d);
    REQUIRE_FALSE(sm.state().style.italic);
    REQUIRE(near(sm.state().style.size_scale, 1.0));
    REQUIRE(near(sm.state().baseline_shift, 0.0));
}

// ----------------------------------------------------------------------------
//  \sp1..20 / \rp1..20
// ----------------------------------------------------------------------------
TEST_CASE("All 20 save/restore positions parse and round-trip", "[t012][positions]") {
    for (int i = 1; i <= 20; ++i) {
        const std::string src = "\\sp" + std::to_string(i) + " x\\rp" + std::to_string(i) + " y";
        const auto d = parse_mathtext(src);
        INFO("position " << i);
        REQUIRE(d.ok());
        REQUIRE(d.tokens[0].kind == MathTextKind::SavePosition);
        REQUIRE(d.tokens[0].value == i);
        REQUIRE(d.tokens[2].kind == MathTextKind::RestorePosition);
        REQUIRE(d.tokens[2].value == i);
        REQUIRE(serialize_mathtext(d) == src);
    }
}

TEST_CASE("Positions out of range are reported as issues", "[t012][positions][error]") {
    REQUIRE_FALSE(parse_mathtext("\\sp0 x").ok());
    REQUIRE_FALSE(parse_mathtext("\\sp21 x").ok());
    REQUIRE_FALSE(parse_mathtext("\\rp0 x").ok());
    REQUIRE_FALSE(parse_mathtext("\\rp21 x").ok());
    REQUIRE_FALSE(parse_mathtext("\\sp x").ok());
    REQUIRE_FALSE(parse_mathtext_strict("\\rp21 x").has_value());
}

TEST_CASE("Saved positions survive brace scopes", "[t012][positions][scope]") {
    // App. B example row 3: \sp1 ... {\fs200 ... \sp2 } ... \rp1 ... \rp2
    const auto d = parse_mathtext(
        "\\sp1 {\\fs200 \\f\"Symbol\" \\a229 \\sp2 }{\\rp1 \\dn90 \\fs75 i=1\\rp1 \\up220 n}"
        "\\rp2 \\up25 X\\dn50 {\\fs75 i}\\up50 Y\\dn50 {\\fs75 i}\\up50 = S{\\dn50 {\\fs75 XY}\\up50 }");
    REQUIRE(d.ok());

    MathTextStateMachine sm;
    // Walk token by token so we can inspect positions at the interesting points.
    bool saw_rp1_first = false;
    bool saw_rp1_second = false;
    bool saw_after_rp2 = false;
    double shift_at_first_rp1 = 0.0;
    double shift_at_second_rp1 = 0.0;
    double shift_after_rp2 = 0.0;
    for (const auto& t : d.tokens) {
        sm.apply(t);
        if (t.kind == MathTextKind::RestorePosition && t.value == 1) {
            if (!saw_rp1_first) {
                saw_rp1_first = true;
                shift_at_first_rp1 = sm.state().baseline_shift;
            } else if (!saw_rp1_second) {
                saw_rp1_second = true;
                shift_at_second_rp1 = sm.state().baseline_shift;
            }
        }
        if (t.kind == MathTextKind::RestorePosition && t.value == 2) {
            saw_after_rp2 = true;
            shift_after_rp2 = sm.state().baseline_shift;
        }
    }
    REQUIRE(saw_rp1_first);
    REQUIRE(saw_rp1_second);
    REQUIRE(saw_after_rp2);
    // \sp1 was issued at baseline 0 (size 1.0) inside/despite the outer scope.
    REQUIRE(near(shift_at_first_rp1, 0.0));
    // After \dn90 at size 1.0 the baseline is -0.9; \fs75 then \rp1 returns to 0.
    REQUIRE(near(shift_at_second_rp1, 0.0));
    // \sp2 was saved at baseline 0 inside the {\fs200 ...} scope; the closing
    // brace restores size but not baseline or saved positions, so \rp2 -> 0.
    REQUIRE(near(shift_after_rp2, 0.0));
    // After \rp2, \up25 / \dn50 / \up50 / \dn50 / \up50 ops cancel to +0.25,
    // then the trailing {\dn50 {\fs75 XY}\up50 } moves down and back up.
    REQUIRE(near(sm.state().baseline_shift, 0.25));
    REQUIRE(near(sm.state().style.size_scale, 1.0));
}

TEST_CASE("\\rp without prior \\sp returns to baseline start", "[t012][positions][baseline]") {
    const auto d = parse_mathtext("\\up50 A\\rp7 B");
    REQUIRE(d.ok());
    MathTextStateMachine sm;
    sm.apply(d);
    REQUIRE(near(sm.state().baseline_shift, 0.0));
}

TEST_CASE("Baseline shift follows current font size", "[t012][baseline]") {
    // \up100 at 200% size then 50% down at the same size.
    const auto d = parse_mathtext("\\fs200 \\up100 \\dn50 ");
    REQUIRE(d.ok());
    MathTextStateMachine sm;
    sm.apply(d);
    // \up100: +1.0 * 2.0 = +2.0 em; \dn50: -0.5 * 2.0 = -1.0 em => +1.0.
    REQUIRE(near(sm.state().baseline_shift, 1.0));
}

// ----------------------------------------------------------------------------
//  Errors / strict parsing
// ----------------------------------------------------------------------------
TEST_CASE("Malformed instructions are reported but preserved in raw form", "[t012][error]") {
    const char* bad[] = {
        "\\foo x",              // unknown instruction
        "\\a256 x",             // ANSI code out of range
        "\\a x",                // missing argument
        "\\color (256,0,0,0) ", // component out of range
        "\\color (1,2,3) ",     // too few components
        "\\color (1,2,3,4 ",    // missing ')'
        "\\color x",            // missing tuple
        "\\dt \"fmt\" ",        // missing '('
        "\\dt(\"fmt\" ",        // missing ')'
        "\\f Symbol ",          // unquoted typeface
        "\\f\"Symbol",          // unterminated quote
        "\\fs50x",              // missing terminator
    };
    for (const char* src : bad) {
        INFO("source: " << src);
        const MathTextDoc d = parse_mathtext(src);
        REQUIRE_FALSE(d.ok());
        REQUIRE_FALSE(d.issues.empty());
        REQUIRE(serialize_mathtext(d) == src);
        REQUIRE_FALSE(parse_mathtext_strict(src).has_value());
        REQUIRE(parse_mathtext_strict(src).error().code == gs::core::ErrorCode::ParseError);
    }
}

TEST_CASE("Valid inputs pass strict parsing", "[t012][error]") {
    const auto res = parse_mathtext_strict("\\b Bold \\color (1,2,3,4) \\dt(\"HH:mm\") x");
    REQUIRE(res.has_value());
    REQUIRE(res->ok());
    REQUIRE(res->tokens.size() >= 4);
}

TEST_CASE("NewLine instruction does not require a trailing space in strict mode",
          "[t012][newline][f01]") {
    for (std::string_view src : {
             std::string_view("Line1\\nLine2"),
             std::string_view("Line1\\n Line2"),
             std::string_view("\\b Line1\\n\\i Line2"),
             std::string_view("Line1\\n"),
         }) {
        INFO("source: " << src);
        const auto res = parse_mathtext_strict(src);
        REQUIRE(res.has_value());
        REQUIRE(res->ok());
        REQUIRE(serialize_mathtext(*res) == src);
    }
}

// ----------------------------------------------------------------------------
//  Programmatic construction & canonical serialization
// ----------------------------------------------------------------------------
TEST_CASE("Canonical serializer emits lowercase instructions with terminators", "[t012][serialize]") {
    MathTextDoc doc;
    {
        MathTextToken t;
        t.kind = MathTextKind::Bold;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::FontFace;
        t.text = "Symbol";
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::FontScale;
        t.value = 200;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::ColorRGBA;
        t.color = {1, 2, 3, 4};
        t.has_color = true;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::ColorName;
        t.text = "red";
        t.color = math_text_named_color("red");
        t.has_color = true;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::ColorChannel;
        t.text = "rgba";
        t.value = 128;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::BaselineUp;
        t.value = 50;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::BaselineDown;
        t.value = 50;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::SavePosition;
        t.value = 20;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::RestorePosition;
        t.value = 20;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::AnsiChar;
        t.value = 229;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::DateTime;
        t.text = "yyyy-MM-dd";
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::Text;
        t.text = "a\\b{c}";
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::ScopeOpen;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::Plain;
        doc.tokens.push_back(t);
    }
    {
        MathTextToken t;
        t.kind = MathTextKind::ScopeClose;
        doc.tokens.push_back(t);
    }

    const std::string canonical = serialize_mathtext_canonical(doc);
    REQUIRE(canonical ==
            "\\b \\f\"Symbol\" \\fs200 \\color (1,2,3,4) \\red \\rgba128 \\up50 \\dn50 \\sp20 \\rp20 "
            "\\a229 \\dt(\"yyyy-MM-dd\") a\\\\b\\{c\\}{\\plain }");
    REQUIRE(serialize_mathtext(doc) == canonical);

    // The canonical form parses back cleanly and is stable.
    const auto reparsed = parse_mathtext(canonical);
    REQUIRE(reparsed.ok());
    REQUIRE(serialize_mathtext_canonical(reparsed) == canonical);
}

TEST_CASE("Parsed tokens round-trip through canonical spelling", "[t012][serialize]") {
    for (std::string_view ex : app_b_examples()) {
        const MathTextDoc doc = parse_mathtext(ex);
        REQUIRE(doc.ok());
        const std::string canonical = serialize_mathtext_canonical(doc);
        const MathTextDoc reparsed = parse_mathtext(canonical);
        INFO("canonical: " << canonical);
        REQUIRE(reparsed.ok());
        REQUIRE(kinds(reparsed) == kinds(doc));
        REQUIRE(serialize_mathtext_canonical(reparsed) == canonical);
    }
}

TEST_CASE("Named colour lookup returns the documented palette", "[t012][color]") {
    REQUIRE(math_text_named_color("black").r == 0);
    REQUIRE(math_text_named_color("blue").b == 255);
    REQUIRE(math_text_named_color("green").g == 128);
    REQUIRE(math_text_named_color("cyan").b == 255);
    REQUIRE(math_text_named_color("red").r == 255);
    REQUIRE(math_text_named_color("magenta").g == 0);
    REQUIRE(math_text_named_color("yellow").r == 255);
    REQUIRE(math_text_named_color("white").r == 255);
    REQUIRE(math_text_named_color("gray").r == 128);
}
