#pragma once
// =============================================================================
//  gs_core/style.hpp — common visual style, colormap & level contracts
//  (Doc 02 §2.3, Ch. 29). C++20 standard library only; zero heavy deps.
// =============================================================================
//
//  Colormap sampling semantics (Colormap::sample):
//
//  * Normalization. The sample value is mapped to a normalized position
//    t in [0, 1] over the domain [data_min, data_max].
//      - Linear domain:      t = (value - data_min) / (data_max - data_min)
//      - Logarithmic domain: t = (log10(value) - log10(lo)) / (log10(hi) - log10(lo))
//        with lo = data_min, hi = data_max. Only a positive domain can be
//        represented on a log10 scale; a non-positive data_min is floored to
//        std::numeric_limits<double>::min() and values <= data_min map to 0.
//    Values outside [data_min, data_max] clamp to the nearest end colour.
//    NaN and a degenerate/invalid domain (data_max <= data_min) map to t = 0.
//
//  * Colour lookup. Color stops are sorted ascending by position_0_1.
//    Positions are normalized colormap positions: a sample below the first
//    stop position yields the first stop colour, above the last stop
//    position the last stop colour.
//    "reversed" mirrors the colour lookup (t -> 1 - t) so the colour that was
//    associated with the low end is mapped to the high end. The opacity ramp
//    is NOT mirrored: opacity stops stay attached to their data values.
//
//  * Interpolation between adjacent colour stops (u in [0, 1], 0 = left stop):
//      Linear      f = u                                  channel = lerp(c0, c1, f)
//      Reverse     f = 1 - u                              (colours reversed per segment)
//      Cosine      f = 0.5 - 0.5 * cos(pi * u)            (180° cosine segment, smooth S)
//      FlatStart   colour of the left stop for the whole segment
//      FlatMiddle  colour of the midpoint (lerp(c0, c1, 0.5)) for the whole segment
//      FlatEnd     colour of the right stop for the whole segment
//      HslCw       hue wheel clockwise        (hue decreasing)
//      HslCcw      hue wheel counterclockwise (hue increasing)
//      HslShortest hue path with the smaller angular distance (0..180)
//      HslLongest  hue path with the larger angular distance (180..360)
//    Hue is in degrees [0, 360) with red = 0, yellow = 60, green = 120,
//    cyan = 180, blue = 240, magenta = 300; increasing hue runs
//    counterclockwise. Saturation and luminosity (HSL, not HSV) are
//    interpolated linearly. An achromatic endpoint (S = 0) borrows the hue of
//    the other endpoint so gray -> colour blends do not sweep through
//    unrelated hues. For HslCw/HslCcw equal endpoint hues yield no rotation;
//    HslLongest with equal hues rotates a full 360°.
//    Channel blending for the RGB modes is linear in the R, G, B, A channels
//    (8-bit, rounded half away from zero, clamped to 0..255).
//
//  * Opacity. Opacity stops are sorted ascending by position_0_1 and blended
//    linearly (independent of the colour interpolation mode). When
//    opacity_stops is empty the opacity is 1. The final alpha channel is
//    round(colorAlpha * opacity), where colorAlpha is the interpolated alpha
//    channel of the colour stops (255 unless the stops carry alpha, e.g.
//    legacy .CLR rows).
//
//  * Degenerate input. An empty color_stops list samples to opaque black.
// =============================================================================

#include <gs/core/types.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gs::core {

// --- Colormap primitives -----------------------------------------------------

enum class InterpolationMode : uint8_t {
    Linear, Reverse, Cosine, FlatStart, FlatMiddle, FlatEnd,
    HslCw, HslCcw, HslShortest, HslLongest
};

// Canonical names: "Linear", "Reverse", "Cosine", "FlatStart", "FlatMiddle",
// "FlatEnd", "HslCw", "HslCcw", "HslShortest", "HslLongest".
[[nodiscard]] std::string_view interpolation_mode_name(InterpolationMode mode) noexcept;

// Case-insensitive lookup that ignores spaces, underscores and hyphens
// ("flat middle", "HSL_CW" and "hslcw" all resolve). Returns std::nullopt for
// unknown text.
[[nodiscard]] std::optional<InterpolationMode> parse_interpolation_mode(std::string_view text);

struct ColorStop {
    double position_0_1{0.0};           // Normalized [0.0, 1.0] for Z-range portability (.CLR)
    ColorRGBA color{0, 0, 0, 255};
};

struct OpacityStop {
    double position_0_1{0.0};
    float opacity_0_1{1.0f};
};

struct Colormap {
    std::string name{"Terrain"};
    std::vector<ColorStop> color_stops;
    std::vector<OpacityStop> opacity_stops;
    InterpolationMode interp{InterpolationMode::Linear};
    bool logarithmic{false};
    bool use_data_limits{true};
    double data_min{0.0}, data_max{1.0};
    bool reversed{false};

    // Maps a data value to its RGBA colour (see file header for exact rules).
    [[nodiscard]] ColorRGBA sample(double value) const noexcept;
};

// --- Line / fill / symbol / font primitives ----------------------------------

struct LineStyle {
    std::string pattern_name{"Solid"};  // "Invisible", "Solid", standard, custom, or complex geologic
    std::vector<float> custom_dashes_in{};
    ColorRGBA color{0, 0, 0, 255};
    float width_in{0.0f};               // 0.0 == 1 device pixel; max 0.5 in
    std::string start_arrow{"None"};
    std::string end_arrow{"None"};
    float arrow_scale{1.0f};
};

struct FillStyle {
    std::string pattern_name{"None"};   // 315 stock + USGS geologic + external bitmap
    ColorRGBA fg_color{0, 0, 0, 255};
    ColorRGBA bg_color{255, 255, 255, 0};
    bool bg_opaque{false};
    bool stretch{false};
    float offset_x{0.0f}, offset_y{0.0f};
    float scale_x{1.0f}, scale_y{1.0f};
};

struct SymbolStyle {
    std::string font_family{"MSI Default Symbols"};
    uint32_t glyph_index{0};            // 0-based (script/ASCII index = glyph_index + 32)
    float size_in{0.12f};               // [0.0, 4.0] in
    ColorRGBA fill_color{0, 0, 0, 255};
    ColorRGBA line_color{0, 0, 0, 255};
};

struct FontStyle {
    static constexpr uint8_t kBold      = 16;
    static constexpr uint8_t kItalic    = 32;
    static constexpr uint8_t kStrike    = 64;
    static constexpr uint8_t kUnderline = 128;

    static constexpr uint8_t kAlignLeft   = 0;
    static constexpr uint8_t kAlignCenter = 1;
    static constexpr uint8_t kAlignRight  = 2;

    static constexpr uint8_t kVAlignTop      = 0;
    static constexpr uint8_t kVAlignBaseline = 1;
    static constexpr uint8_t kVAlignBottom   = 2;
    static constexpr uint8_t kVAlignCenter   = 3;

    std::string family{"Arial"};
    float size_pt{10.0f};               // [0.0, 720.0] pt
    ColorRGBA fg_color{0, 0, 0, 255};
    ColorRGBA bg_color{255, 255, 255, 0};
    uint8_t flags{0};                   // bitmask: 16=Bold, 32=Italic, 64=Strike, 128=Underline
    uint8_t h_align{0};                 // 0=Left, 1=Center, 2=Right
    uint8_t v_align{0};                 // 0=Top, 1=Baseline, 2=Bottom, 3=Center
};

// --- Contour / wireframe levels ----------------------------------------------

struct ContourLevel {
    double z{0.0};
    LineStyle line;
    FillStyle fill;
    bool show_label{false};
    bool show_hachure{false};
};

struct LevelTable {
    std::vector<ContourLevel> levels;   // Sorted ascending by z (.LVL)
};

// Stable-sorts levels ascending by z (keeps the relative order of equal z).
void sort_levels(LevelTable& table);

} // namespace gs::core
