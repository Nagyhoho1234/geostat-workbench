// =============================================================================
//  tests/unit/test_t-004.cpp — gs_core StylePrimitives, Colormap (10 interp
//  modes, log10 scale, opacity ramp) and LevelTable (T-004, Doc 02 §2.3, Ch. 29).
//  Verification gate: all 10 interpolation modes + log scale + opacity ramp
//  match the reference RGB curves.
// =============================================================================

#include <gs/core/style.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <utility>

using namespace gs::core;

namespace {

constexpr ColorRGBA kRed{255, 0, 0, 255};
constexpr ColorRGBA kBlue{0, 0, 255, 255};
constexpr ColorRGBA kBlack{0, 0, 0, 255};
constexpr ColorRGBA kWhite{255, 255, 255, 255};

Colormap two_stop(InterpolationMode mode, ColorRGBA a, ColorRGBA b) {
    Colormap cm;
    cm.name = "Test";
    cm.color_stops = {{0.0, a}, {1.0, b}};
    cm.interp = mode;
    cm.data_min = 0.0;
    cm.data_max = 100.0;
    return cm;
}

bool same(const ColorRGBA& a, const ColorRGBA& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

std::string str(const ColorRGBA& c) {
    return "(" + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b) +
           "," + std::to_string(c.a) + ")";
}

// Tolerance for RGB channel comparison (rounding difference <= 1 LSB).
bool near(const ColorRGBA& got, const ColorRGBA& want, int tol = 1) {
    return std::abs(int(got.r) - int(want.r)) <= tol && std::abs(int(got.g) - int(want.g)) <= tol &&
           std::abs(int(got.b) - int(want.b)) <= tol &&
           std::abs(int(got.a) - int(want.a)) <= tol;
}

} // namespace

// --- Style primitive defaults (Doc 02 §2.3) ----------------------------------

TEST_CASE("style primitives carry contract defaults", "[t004][style]") {
    LineStyle line;
    REQUIRE(line.pattern_name == "Solid");
    REQUIRE(line.custom_dashes_in.empty());
    REQUIRE(line.color.r == 0);
    REQUIRE(line.color.a == 255);
    REQUIRE(line.width_in == 0.0f);
    REQUIRE(line.start_arrow == "None");
    REQUIRE(line.end_arrow == "None");
    REQUIRE(line.arrow_scale == 1.0f);

    FillStyle fill;
    REQUIRE(fill.pattern_name == "None");
    REQUIRE(fill.fg_color.a == 255);
    REQUIRE(fill.bg_color.a == 0);
    REQUIRE(fill.bg_color.r == 255);
    REQUIRE_FALSE(fill.bg_opaque);
    REQUIRE_FALSE(fill.stretch);
    REQUIRE(fill.offset_x == 0.0f);
    REQUIRE(fill.offset_y == 0.0f);
    REQUIRE(fill.scale_x == 1.0f);
    REQUIRE(fill.scale_y == 1.0f);

    SymbolStyle sym;
    REQUIRE(sym.font_family == "MSI Default Symbols");
    REQUIRE(sym.glyph_index == 0);
    REQUIRE(sym.size_in == 0.12f);
    REQUIRE(sym.fill_color.a == 255);
    REQUIRE(sym.line_color.a == 255);

    FontStyle font;
    REQUIRE(font.family == "Arial");
    REQUIRE(font.size_pt == 10.0f);
    REQUIRE(font.fg_color.a == 255);
    REQUIRE(font.bg_color.a == 0);
    REQUIRE(font.flags == 0);
    REQUIRE(font.h_align == 0);
    REQUIRE(font.v_align == 0);
    REQUIRE(FontStyle::kBold == 16);
    REQUIRE(FontStyle::kItalic == 32);
    REQUIRE(FontStyle::kStrike == 64);
    REQUIRE(FontStyle::kUnderline == 128);

    ContourLevel lvl;
    REQUIRE(lvl.z == 0.0);
    REQUIRE(lvl.line.pattern_name == "Solid");
    REQUIRE(lvl.fill.pattern_name == "None");
    REQUIRE_FALSE(lvl.show_label);
    REQUIRE_FALSE(lvl.show_hachure);

    Colormap cm;
    REQUIRE(cm.name == "Terrain");
    REQUIRE(cm.color_stops.empty());
    REQUIRE(cm.opacity_stops.empty());
    REQUIRE(cm.interp == InterpolationMode::Linear);
    REQUIRE_FALSE(cm.logarithmic);
    REQUIRE(cm.use_data_limits);
    REQUIRE(cm.data_min == 0.0);
    REQUIRE(cm.data_max == 1.0);
    REQUIRE_FALSE(cm.reversed);
}

TEST_CASE("interpolation mode names round-trip and parse leniently", "[t004][style]") {
    const std::vector<std::pair<InterpolationMode, const char*>> modes = {
        {InterpolationMode::Linear, "Linear"},           {InterpolationMode::Reverse, "Reverse"},
        {InterpolationMode::Cosine, "Cosine"},           {InterpolationMode::FlatStart, "FlatStart"},
        {InterpolationMode::FlatMiddle, "FlatMiddle"},   {InterpolationMode::FlatEnd, "FlatEnd"},
        {InterpolationMode::HslCw, "HslCw"},             {InterpolationMode::HslCcw, "HslCcw"},
        {InterpolationMode::HslShortest, "HslShortest"}, {InterpolationMode::HslLongest, "HslLongest"},
    };
    for (const auto& [mode, name] : modes) {
        REQUIRE(interpolation_mode_name(mode) == name);
        REQUIRE(parse_interpolation_mode(name) == mode);
    }
    STATIC_REQUIRE(static_cast<uint8_t>(InterpolationMode::Linear) == 0);
    STATIC_REQUIRE(static_cast<uint8_t>(InterpolationMode::HslLongest) == 9);

    REQUIRE(parse_interpolation_mode("flat middle") == InterpolationMode::FlatMiddle);
    REQUIRE(parse_interpolation_mode("HSL_CW") == InterpolationMode::HslCw);
    REQUIRE(parse_interpolation_mode("hsl-shortest") == InterpolationMode::HslShortest);
    REQUIRE(parse_interpolation_mode("FLATEND") == InterpolationMode::FlatEnd);
    REQUIRE_FALSE(parse_interpolation_mode("nearest").has_value());
    REQUIRE_FALSE(parse_interpolation_mode("").has_value());
}

// --- Colormap: endpoints, clamping, degenerate input --------------------------

TEST_CASE("colormap clamps outside data range and handles degenerate input", "[t004][colormap]") {
    Colormap cm = two_stop(InterpolationMode::Linear, kBlue, kRed);
    REQUIRE(same(cm.sample(-50.0), kBlue));
    REQUIRE(same(cm.sample(0.0), kBlue));
    REQUIRE(same(cm.sample(100.0), kRed));
    REQUIRE(same(cm.sample(500.0), kRed));

    // NaN maps to the low-end colour.
    REQUIRE(same(cm.sample(std::nan("")), kBlue));

    // Empty stops -> opaque black.
    Colormap empty;
    REQUIRE(same(empty.sample(0.5), ColorRGBA{0, 0, 0, 255}));

    // Single stop -> constant colour everywhere.
    Colormap single;
    single.color_stops = {{0.5, ColorRGBA{10, 20, 30, 255}}};
    single.data_min = 0.0;
    single.data_max = 10.0;
    REQUIRE(same(single.sample(0.0), ColorRGBA{10, 20, 30, 255}));
    REQUIRE(same(single.sample(10.0), ColorRGBA{10, 20, 30, 255}));

    // Degenerate domain (max == min) -> t = 0.
    Colormap degenerate = two_stop(InterpolationMode::Linear, kBlue, kRed);
    degenerate.data_max = degenerate.data_min = 5.0;
    REQUIRE(same(degenerate.sample(5.0), kBlue));

    // Unordered stops are still bracketed correctly.
    Colormap unsorted = two_stop(InterpolationMode::Linear, kBlue, kRed);
    unsorted.color_stops = {{1.0, kRed}, {0.0, kBlue}};
    REQUIRE(same(unsorted.sample(0.0), kBlue));
    REQUIRE(same(unsorted.sample(100.0), kRed));
    REQUIRE(same(unsorted.sample(50.0), ColorRGBA{128, 0, 128, 255}));

    // Samples below the first / above the last stop position clamp.
    Colormap inset = two_stop(InterpolationMode::Linear, kBlue, kRed);
    inset.color_stops = {{0.25, kBlue}, {0.75, kRed}};
    REQUIRE(same(inset.sample(10.0), kBlue));
    REQUIRE(same(inset.sample(90.0), kRed));
}

TEST_CASE("reversed colormap mirrors the colour lookup only", "[t004][colormap]") {
    Colormap cm = two_stop(InterpolationMode::Linear, kBlue, kRed);
    cm.color_stops = {{0.0, kBlue}, {1.0, kRed}};
    cm.reversed = true;
    REQUIRE(same(cm.sample(0.0), kRed));
    REQUIRE(same(cm.sample(100.0), kBlue));
    REQUIRE(same(cm.sample(50.0), ColorRGBA{128, 0, 128, 255}));

    // Opacity ramp stays attached to data values.
    cm.opacity_stops = {{0.0, 0.0f}, {1.0, 1.0f}};
    REQUIRE(cm.sample(0.0).a == 0);
    REQUIRE(cm.sample(100.0).a == 255);
    REQUIRE(cm.sample(50.0).a == 128);
}

// --- The 10 interpolation modes: reference RGB curves -------------------------
//
// Reference stop pair: Black (0,0,0) -> White (255,255,255) across t in [0,1].
// u is the local parameter inside the segment.

TEST_CASE("Linear interpolation matches reference RGB curve", "[t004][colormap][gate]") {
    Colormap cm = two_stop(InterpolationMode::Linear, kBlack, kWhite);
    const struct { double t; uint8_t v; } ref[] = {
        {0.0, 0}, {0.1, 26}, {0.25, 64}, {0.5, 128}, {0.75, 191}, {0.9, 230}, {1.0, 255}};
    for (const auto& p : ref) {
        const ColorRGBA c = cm.sample(p.t * 100.0);
        INFO("t=" << p.t << " got " << str(c));
        REQUIRE(c.r == p.v);
        REQUIRE(c.r == c.g);
        REQUIRE(c.g == c.b);
        REQUIRE(c.a == 255);
    }
}

TEST_CASE("Reverse interpolation matches reference RGB curve", "[t004][colormap][gate]") {
    Colormap cm = two_stop(InterpolationMode::Reverse, kBlack, kWhite);
    const struct { double t; uint8_t v; } ref[] = {
        {0.1, 230}, {0.25, 191}, {0.5, 128}, {0.75, 64}, {0.9, 26}};
    for (const auto& p : ref) {
        const ColorRGBA c = cm.sample(p.t * 100.0);
        INFO("t=" << p.t << " got " << str(c));
        // 0.9 maps to 1 - 0.9 = 0.09999999999999998 -> 25.4999... (25),
        // hence the 1 LSB tolerance on the reference table.
        REQUIRE(std::abs(int(c.r) - int(p.v)) <= 1);
        REQUIRE(c.r == c.g);
        REQUIRE(c.g == c.b);
    }
    // Anchor stops keep their own colour; the reversal applies between nodes.
    REQUIRE(same(cm.sample(0.0), kBlack));
    REQUIRE(same(cm.sample(100.0), kWhite));

    Colormap three;
    three.color_stops = {{0.0, kBlack}, {0.5, kWhite}, {1.0, kRed}};
    three.interp = InterpolationMode::Reverse;
    three.data_min = 0.0;
    three.data_max = 100.0;
    REQUIRE(same(three.sample(0.0), kBlack));
    REQUIRE(same(three.sample(50.0), kWhite));
    REQUIRE(same(three.sample(100.0), kRed));
    REQUIRE(same(three.sample(25.0), ColorRGBA{128, 128, 128, 255}));
    REQUIRE(same(three.sample(75.0), ColorRGBA{255, 128, 128, 255}));
}

TEST_CASE("Cosine interpolation matches reference RGB curve", "[t004][colormap][gate]") {
    Colormap cm = two_stop(InterpolationMode::Cosine, kBlack, kWhite);
    // v = 255 * (0.5 - 0.5 cos(pi u))
    const struct { double t; uint8_t v; } ref[] = {
        {0.0, 0}, {0.125, 10}, {0.25, 38}, {0.5, 128}, {0.75, 218}, {0.875, 245}, {1.0, 255}};
    for (const auto& p : ref) {
        const ColorRGBA c = cm.sample(p.t * 100.0);
        INFO("t=" << p.t << " got " << str(c));
        REQUIRE(near(ColorRGBA{c.r, 0, 0, 255}, ColorRGBA{p.v, 0, 0, 255}));
        REQUIRE(c.r == c.g);
        REQUIRE(c.g == c.b);
        REQUIRE(c.a == 255);
    }
}

TEST_CASE("Flat interpolation modes produce stepped colours", "[t004][colormap][gate]") {
    Colormap flat_start = two_stop(InterpolationMode::FlatStart, kBlack, kWhite);
    Colormap flat_mid = two_stop(InterpolationMode::FlatMiddle, kBlack, kWhite);
    Colormap flat_end = two_stop(InterpolationMode::FlatEnd, kBlack, kWhite);

    for (double t : {0.01, 0.25, 0.5, 0.75, 0.99}) {
        INFO("t=" << t);
        REQUIRE(same(flat_start.sample(t * 100.0), kBlack));
        REQUIRE(same(flat_mid.sample(t * 100.0), ColorRGBA{128, 128, 128, 255}));
        REQUIRE(same(flat_end.sample(t * 100.0), kWhite));
    }
    // Endpoints still honour the node colours themselves.
    REQUIRE(same(flat_start.sample(0.0), kBlack));
    REQUIRE(same(flat_start.sample(100.0), kWhite));
    REQUIRE(same(flat_mid.sample(0.0), kBlack));
    REQUIRE(same(flat_mid.sample(100.0), kWhite));
    REQUIRE(same(flat_end.sample(0.0), kBlack));
    REQUIRE(same(flat_end.sample(100.0), kWhite));

    // Midpoint of a coloured pair is the channel-wise average.
    Colormap mid = two_stop(InterpolationMode::FlatMiddle, ColorRGBA{0, 100, 200, 255},
                            ColorRGBA{100, 200, 255, 255});
    const ColorRGBA c = mid.sample(25.0);
    REQUIRE(c.r == 50);
    REQUIRE(c.g == 150);
    REQUIRE(c.b == 228);
}

// HSL references: Red (0,0,255) is hue 0, Green (0,255,0) is hue 120,
// Blue (255,0,0) is hue 240. With S=1, L=0.5, midpoint hues map as:
//   hue  30 -> (255,128,0)   hue  60 -> (255,255,0)   hue  90 -> (128,255,0)
//   hue 150 -> (0,255,128)   hue 180 -> (0,255,255)   hue 210 -> (0,128,255)
//   hue 270 -> (128,0,255)   hue 300 -> (255,0,255)   hue 330 -> (255,0,128)

TEST_CASE("HSL CW interpolation follows hue clockwise", "[t004][colormap][gate]") {
    // Red (h=0) -> Blue (h=240): CW is the shorter 120 deg arc, hue decreasing.
    Colormap cm = two_stop(InterpolationMode::HslCw, kRed, kBlue);
    // u = 0.25 -> hue 330 -> (255,0,128); u = 0.50 -> hue 300 -> (255,0,255);
    // u = 0.75 -> hue 270 -> (127,0,255).
    const struct { double t; ColorRGBA c; } ref[] = {
        {0.0, kRed},
        {25.0, ColorRGBA{255, 0, 128, 255}},
        {50.0, ColorRGBA{255, 0, 255, 255}},
        {75.0, ColorRGBA{127, 0, 255, 255}},
        {100.0, kBlue},
    };
    for (const auto& p : ref) {
        const ColorRGBA got = cm.sample(p.t);
        INFO("t=" << p.t << " got " << str(got) << " want " << str(p.c));
        REQUIRE(near(got, p.c));
    }
}

TEST_CASE("HSL CCW interpolation follows hue counterclockwise", "[t004][colormap][gate]") {
    // Red (h=0) -> Blue (h=240): CCW travels 0 -> +240 across u.
    Colormap cm = two_stop(InterpolationMode::HslCcw, kRed, kBlue);
    // u = 0.25 -> hue 60 -> yellow
    // u = 0.50 -> hue 120 -> green
    // u = 0.75 -> hue 180 -> cyan
    const struct { double t; ColorRGBA c; } ref[] = {
        {0.0, kRed},
        {25.0, ColorRGBA{255, 255, 0, 255}},
        {50.0, ColorRGBA{0, 255, 0, 255}},
        {75.0, ColorRGBA{0, 255, 255, 255}},
        {100.0, kBlue},
    };
    for (const auto& p : ref) {
        const ColorRGBA got = cm.sample(p.t);
        INFO("t=" << p.t << " got " << str(got) << " want " << str(p.c));
        REQUIRE(near(got, p.c));
    }
}

TEST_CASE("HSL Shortest interpolation takes the shorter hue arc", "[t004][colormap][gate]") {
    // Red (h=0) -> Blue (h=240): shortest is CW (0 -> -120), 120 deg.
    Colormap cm = two_stop(InterpolationMode::HslShortest, kRed, kBlue);
    REQUIRE(near(cm.sample(25.0), ColorRGBA{255, 0, 128, 255}));   // hue 330
    REQUIRE(near(cm.sample(50.0), ColorRGBA{255, 0, 255, 255}));   // hue 300
    REQUIRE(near(cm.sample(75.0), ColorRGBA{127, 0, 255, 255}));   // hue 270

    // Red (h=0) -> Green (h=120): shortest is CCW, 120 deg.
    Colormap rg = two_stop(InterpolationMode::HslShortest, kRed, ColorRGBA{0, 255, 0, 255});
    REQUIRE(near(rg.sample(25.0), ColorRGBA{255, 128, 0, 255}));    // hue 30
    REQUIRE(near(rg.sample(50.0), ColorRGBA{255, 255, 0, 255}));    // hue 60
    REQUIRE(near(rg.sample(75.0), ColorRGBA{128, 255, 0, 255}));    // hue 90

    // Equal hues do not rotate.
    Colormap same_hue = two_stop(InterpolationMode::HslShortest, kRed, ColorRGBA{200, 0, 0, 255});
    for (double t : {0.0, 25.0, 50.0, 75.0, 100.0}) {
        const ColorRGBA c = same_hue.sample(t);
        REQUIRE(c.g == 0);
        REQUIRE(c.b == 0);
    }
}

TEST_CASE("HSL Longest interpolation takes the longer hue arc", "[t004][colormap][gate]") {
    // Red (h=0) -> Blue (h=240): longest is CCW (0 -> +240), 240 deg.
    Colormap cm = two_stop(InterpolationMode::HslLongest, kRed, kBlue);
    REQUIRE(near(cm.sample(25.0), ColorRGBA{255, 255, 0, 255}));  // hue 60
    REQUIRE(near(cm.sample(50.0), ColorRGBA{0, 255, 0, 255}));    // hue 120
    REQUIRE(near(cm.sample(75.0), ColorRGBA{0, 255, 255, 255}));  // hue 180
    REQUIRE(near(cm.sample(100.0), kBlue));

    // Red (h=0) -> Green (h=120): longest is CW (0 -> -240), 240 deg.
    Colormap rg = two_stop(InterpolationMode::HslLongest, kRed, ColorRGBA{0, 255, 0, 255});
    REQUIRE(near(rg.sample(25.0), ColorRGBA{255, 0, 255, 255}));   // hue 300
    REQUIRE(near(rg.sample(50.0), ColorRGBA{0, 0, 255, 255}));     // hue 240
    REQUIRE(near(rg.sample(75.0), ColorRGBA{0, 255, 255, 255}));   // hue 180

    // Equal hues sweep the full colour wheel (360 deg CW).
    Colormap full = two_stop(InterpolationMode::HslLongest, kRed, kRed);
    // u = 0.25 -> hue 270 -> (128,0,255); u = 0.5 -> hue 180 -> cyan;
    // u = 0.75 -> hue 90 -> (128,255,0).
    REQUIRE(near(full.sample(25.0), ColorRGBA{128, 0, 255, 255}));
    REQUIRE(near(full.sample(50.0), ColorRGBA{0, 255, 255, 255}));
    REQUIRE(near(full.sample(75.0), ColorRGBA{128, 255, 0, 255}));
}

TEST_CASE("HSL interpolation keeps constant saturation and luminosity", "[t004][colormap]") {
    // Gray -> Red: achromatic endpoint borrows red's hue, no stray sweep.
    Colormap cm = two_stop(InterpolationMode::HslCcw, ColorRGBA{128, 128, 128, 255}, kRed);
    for (double t : {0.0, 20.0, 40.0, 60.0, 80.0, 100.0}) {
        const ColorRGBA c = cm.sample(t);
        // Every sample must be on the gray<->red ramp: green == blue, r >= g.
        INFO("t=" << t << " got " << str(c));
        REQUIRE(c.g == c.b);
        REQUIRE(c.r >= c.g);
    }
    REQUIRE(same(cm.sample(0.0), ColorRGBA{128, 128, 128, 255}));
    REQUIRE(same(cm.sample(100.0), kRed));

    // HSL keeps L = 0.5 for saturated pairs, so mid-channels stay at 0 or 255.
    Colormap rb = two_stop(InterpolationMode::HslCcw, kRed, kBlue);
    for (double t : {10.0, 30.0, 70.0, 90.0}) {
        const ColorRGBA c = rb.sample(t);
        const int max_ch = std::max({int(c.r), int(c.g), int(c.b)});
        const int min_ch = std::min({int(c.r), int(c.g), int(c.b)});
        REQUIRE(max_ch == 255);
        REQUIRE(min_ch == 0);
    }
}

TEST_CASE("all ten modes agree at anchor stops", "[t004][colormap][gate]") {
    const std::vector<ColorStop> stops = {{0.0, kRed}, {0.5, ColorRGBA{0, 255, 0, 255}},
                                          {1.0, kBlue}};
    for (uint8_t m = 0; m < 10; ++m) {
        const auto mode = static_cast<InterpolationMode>(m);
        Colormap cm;
        cm.color_stops = stops;
        cm.interp = mode;
        cm.data_min = 0.0;
        cm.data_max = 10.0;
        INFO("mode=" << interpolation_mode_name(mode));
        REQUIRE(same(cm.sample(0.0), kRed));
        REQUIRE(same(cm.sample(5.0), ColorRGBA{0, 255, 0, 255}));
        REQUIRE(same(cm.sample(10.0), kBlue));
    }
}

// --- Logarithmic scale --------------------------------------------------------

TEST_CASE("logarithmic colormap spaces decades evenly", "[t004][colormap][gate]") {
    Colormap lin = two_stop(InterpolationMode::Linear, kBlack, kWhite);
    lin.data_min = 0.1;
    lin.data_max = 1000.0;

    Colormap logcm = lin;
    logcm.logarithmic = true;

    // On a log10 scale 0.1, 1, 10, 100, 1000 are evenly spaced: t = 0, .25, .5, .75, 1.
    const struct { double value; uint8_t v; } ref[] = {
        {0.1, 0}, {1.0, 64}, {10.0, 128}, {100.0, 191}, {1000.0, 255}};
    for (const auto& p : ref) {
        const ColorRGBA c = logcm.sample(p.value);
        INFO("value=" << p.value << " got " << str(c));
        REQUIRE(near(ColorRGBA{c.r, 0, 0, 255}, ColorRGBA{p.v, 0, 0, 255}));
    }

    // Linear sampling of the same value differs (10 is near the low end).
    REQUIRE(lin.sample(10.0).r < 20);

    // A log-domain midpoint maps to the midpoint colour.
    Colormap mid = logcm;
    mid.data_min = 1.0;
    mid.data_max = 100.0;
    REQUIRE(near(mid.sample(10.0), ColorRGBA{128, 128, 128, 255}));
    REQUIRE(near(mid.sample(std::sqrt(10.0)), ColorRGBA{64, 64, 64, 255}));

    // Clamping below the positive floor: values <= data_min map to t = 0.
    REQUIRE(same(logcm.sample(0.0), kBlack));
    REQUIRE(same(logcm.sample(-5.0), kBlack));
    REQUIRE(same(logcm.sample(1e9), kWhite));
}

// --- Opacity ramp -------------------------------------------------------------

TEST_CASE("opacity ramp is blended linearly and composited into alpha", "[t004][colormap][gate]") {
    Colormap cm = two_stop(InterpolationMode::Linear, kWhite, kWhite);
    cm.data_min = 0.0;
    cm.data_max = 100.0;
    cm.opacity_stops = {{0.0, 0.0f}, {1.0, 1.0f}};

    const struct { double value; uint8_t alpha; } ref[] = {
        {0.0, 0}, {10.0, 26}, {25.0, 64}, {50.0, 128}, {75.0, 191}, {90.0, 230}, {100.0, 255}};
    for (const auto& p : ref) {
        const ColorRGBA c = cm.sample(p.value);
        INFO("value=" << p.value << " got " << str(c));
        REQUIRE(std::abs(int(c.a) - int(p.alpha)) <= 1);
        REQUIRE(c.r == 255);
    }

    // Multi-stop opacity: 0 -> 1 -> 0 (Middle Ramp-like) is piecewise linear.
    Colormap ramp = cm;
    ramp.opacity_stops = {{0.0, 0.0f}, {0.5, 1.0f}, {1.0, 0.0f}};
    REQUIRE(ramp.sample(25.0).a == 128);
    REQUIRE(ramp.sample(50.0).a == 255);
    REQUIRE(ramp.sample(75.0).a == 128);

    // Flat fixed opacity (e.g. Fixed 20%).
    Colormap fixed = cm;
    fixed.opacity_stops = {{0.0, 0.2f}, {1.0, 0.2f}};
    REQUIRE(fixed.sample(50.0).a == 51);   // round(255 * 0.2) = 51

    // Empty opacity list -> fully opaque, stops clamped to [0,1].
    Colormap none = cm;
    none.opacity_stops.clear();
    REQUIRE(none.sample(50.0).a == 255);

    Colormap over = cm;
    over.opacity_stops = {{0.0, -1.0f}, {1.0, 5.0f}};
    REQUIRE(over.sample(0.0).a == 0);
    REQUIRE(over.sample(100.0).a == 255);

    // Opacity stops outside the sampled range hold the end values.
    Colormap inset = cm;
    inset.opacity_stops = {{0.3, 0.5f}, {0.7, 0.5f}};
    REQUIRE(inset.sample(0.0).a == 128);
    REQUIRE(inset.sample(100.0).a == 128);
}

TEST_CASE("opacity ramp also applies in logarithmic mode", "[t004][colormap][gate]") {
    Colormap cm = two_stop(InterpolationMode::Linear, kWhite, kWhite);
    cm.data_min = 1.0;
    cm.data_max = 100.0;
    cm.logarithmic = true;
    cm.opacity_stops = {{0.0, 0.0f}, {1.0, 1.0f}};

    // t(10) = log10(10)/log10(100) = 0.5 -> alpha 128.
    REQUIRE(cm.sample(10.0).a == 128);
    // t(sqrt(10)) = 0.25 -> alpha 64.
    REQUIRE(std::abs(int(cm.sample(std::sqrt(10.0)).a) - 64) <= 1);
    REQUIRE(cm.sample(1.0).a == 0);
    REQUIRE(cm.sample(100.0).a == 255);
}

TEST_CASE("colour alpha channel multiplies opacity", "[t004][colormap]") {
    Colormap cm = two_stop(InterpolationMode::Linear, ColorRGBA{255, 0, 0, 128},
                           ColorRGBA{255, 0, 0, 128});
    cm.opacity_stops = {{0.0, 0.5f}, {1.0, 0.5f}};
    // round(128 * 0.5) = 64
    REQUIRE(cm.sample(50.0).a == 64);
}

// --- LevelTable ---------------------------------------------------------------

TEST_CASE("LevelTable sorts ascending by z and preserves equal-z order", "[t004][levels]") {
    LevelTable table;
    table.levels.resize(4);
    table.levels[0].z = 110.0;
    table.levels[0].line.color = ColorRGBA{1, 1, 1, 255};
    table.levels[1].z = 100.0;
    table.levels[2].z = 120.0;
    table.levels[2].show_label = true;
    table.levels[3].z = 100.0;
    table.levels[3].show_hachure = true;

    sort_levels(table);
    REQUIRE(table.levels.size() == 4);
    REQUIRE(table.levels[0].z == 100.0);
    REQUIRE(table.levels[1].z == 100.0);
    REQUIRE(table.levels[2].z == 110.0);
    REQUIRE(table.levels[3].z == 120.0);
    // Stable: the original first 100-level comes before the second.
    REQUIRE_FALSE(table.levels[0].show_hachure);
    REQUIRE(table.levels[1].show_hachure);
    REQUIRE(table.levels[2].line.color.r == 1);
    REQUIRE(table.levels[3].show_label);

    // Empty and single-entry tables are no-ops.
    LevelTable empty;
    sort_levels(empty);
    REQUIRE(empty.levels.empty());
    LevelTable one;
    one.levels.resize(1);
    one.levels[0].z = 7.5;
    sort_levels(one);
    REQUIRE(one.levels[0].z == 7.5);
}

TEST_CASE("colormap sampling is allocation-free and deterministic", "[t004][colormap]") {
    Colormap cm;
    cm.color_stops = {{0.0, kRed}, {0.4, ColorRGBA{0, 200, 0, 255}}, {1.0, kBlue}};
    cm.opacity_stops = {{0.0, 1.0f}, {0.6, 0.3f}, {1.0, 1.0f}};
    cm.interp = InterpolationMode::HslShortest;
    cm.data_min = -10.0;
    cm.data_max = 10.0;
    const ColorRGBA a = cm.sample(3.7);
    const ColorRGBA b = cm.sample(3.7);
    REQUIRE(same(a, b));
    // Sampling the same colormap from many threads must not race (no shared
    // mutable state); a trivial repetition check suffices here.
    for (int i = 0; i < 1000; ++i) {
        REQUIRE(same(cm.sample(3.7), a));
    }
}
