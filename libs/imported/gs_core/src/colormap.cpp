// =============================================================================
//  gs_core/colormap.cpp — Colormap sampling (10 interpolation modes, log10
//  scale, opacity ramp), interpolation-mode names and LevelTable ordering
//  (Doc 02 §2.3, Ch. 29). C++20 standard library only.
// =============================================================================

#include <gs/core/style.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gs::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

// --- Small numeric helpers ---------------------------------------------------

[[nodiscard]] double clamp01(double v) noexcept {
    if (!(v > 0.0)) return 0.0;  // negative or NaN
    if (v > 1.0) return 1.0;
    return v;
}

[[nodiscard]] uint8_t to_u8(double v) noexcept {
    if (!(v > 0.0)) return 0;    // handles NaN and negatives
    if (v >= 255.0) return 255;
    return static_cast<uint8_t>(std::lround(v));
}

[[nodiscard]] double lerp(double a, double b, double f) noexcept {
    return a + (b - a) * f;
}

[[nodiscard]] uint8_t lerp_channel(uint8_t a, uint8_t b, double f) noexcept {
    return to_u8(lerp(static_cast<double>(a), static_cast<double>(b), f));
}

// --- HSL conversion (h in degrees [0,360), s and l in [0,1]) ------------------

struct HslD {
    double h{0.0};
    double s{0.0};
    double l{0.0};
};

[[nodiscard]] double normalize_hue(double h) noexcept {
    h = std::fmod(h, 360.0);
    if (h < 0.0) h += 360.0;
    if (h >= 360.0) h -= 360.0;
    return h;
}

[[nodiscard]] HslD rgb_to_hsl(const ColorRGBA& c) noexcept {
    const double r = static_cast<double>(c.r) / 255.0;
    const double g = static_cast<double>(c.g) / 255.0;
    const double b = static_cast<double>(c.b) / 255.0;
    const double mx = std::max({r, g, b});
    const double mn = std::min({r, g, b});
    const double l = 0.5 * (mx + mn);

    HslD out;
    out.l = l;
    if (mx == mn) {
        out.h = 0.0;
        out.s = 0.0;
        return out;
    }
    const double d = mx - mn;
    out.s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);

    double h;
    if (mx == r) {
        h = (g - b) / d + (g < b ? 6.0 : 0.0);
    } else if (mx == g) {
        h = (b - r) / d + 2.0;
    } else {
        h = (r - g) / d + 4.0;
    }
    out.h = normalize_hue(h * 60.0);
    return out;
}

[[nodiscard]] double hue_channel(double p, double q, double t) noexcept {
    if (t < 0.0) t += 1.0;
    if (t > 1.0) t -= 1.0;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

[[nodiscard]] ColorRGBA hsl_to_rgb(const HslD& c, uint8_t alpha) noexcept {
    const double l = clamp01(c.l);
    const double s = clamp01(c.s);
    const double h = normalize_hue(c.h) / 360.0;

    if (s == 0.0) {
        const uint8_t v = to_u8(l * 255.0);
        return ColorRGBA{v, v, v, alpha};
    }
    const double q = (l < 0.5) ? l * (1.0 + s) : l + s - l * s;
    const double p = 2.0 * l - q;
    const uint8_t r = to_u8(hue_channel(p, q, h + 1.0 / 3.0) * 255.0);
    const uint8_t g = to_u8(hue_channel(p, q, h) * 255.0);
    const uint8_t b = to_u8(hue_channel(p, q, h - 1.0 / 3.0) * 255.0);
    return ColorRGBA{r, g, b, alpha};
}

// --- Colour interpolation between two stops (u in (0, 1)) --------------------

[[nodiscard]] ColorRGBA lerp_rgba(const ColorRGBA& c0, const ColorRGBA& c1, double f) noexcept {
    return ColorRGBA{lerp_channel(c0.r, c1.r, f), lerp_channel(c0.g, c1.g, f),
                     lerp_channel(c0.b, c1.b, f), lerp_channel(c0.a, c1.a, f)};
}

[[nodiscard]] bool is_hsl_mode(InterpolationMode m) noexcept {
    return m == InterpolationMode::HslCw || m == InterpolationMode::HslCcw ||
           m == InterpolationMode::HslShortest || m == InterpolationMode::HslLongest;
}

[[nodiscard]] ColorRGBA interpolate_rgb_mode(const ColorRGBA& c0, const ColorRGBA& c1,
                                             double u, InterpolationMode mode) noexcept {
    switch (mode) {
        case InterpolationMode::Reverse:
            return lerp_rgba(c0, c1, 1.0 - u);
        case InterpolationMode::Cosine:
            return lerp_rgba(c0, c1, 0.5 - 0.5 * std::cos(kPi * u));
        case InterpolationMode::FlatStart:
            return c0;
        case InterpolationMode::FlatMiddle: {
            ColorRGBA mid{lerp_channel(c0.r, c1.r, 0.5), lerp_channel(c0.g, c1.g, 0.5),
                          lerp_channel(c0.b, c1.b, 0.5), lerp_channel(c0.a, c1.a, 0.5)};
            return mid;
        }
        case InterpolationMode::FlatEnd:
            return c1;
        case InterpolationMode::Linear:
        default:
            return lerp_rgba(c0, c1, u);
    }
}

[[nodiscard]] ColorRGBA interpolate_hsl(const ColorRGBA& c0, const ColorRGBA& c1,
                                        double u, InterpolationMode mode) noexcept {
    HslD a = rgb_to_hsl(c0);
    HslD b = rgb_to_hsl(c1);

    // Achromatic endpoints borrow the partner's hue so gray blends stay in the
    // same hue family instead of sweeping through red.
    if (a.s == 0.0) a.h = b.h;
    if (b.s == 0.0) b.h = a.h;

    const double cw = normalize_hue(a.h - b.h);   // clockwise travel, hue decreasing
    const double ccw = normalize_hue(b.h - a.h);  // counterclockwise, hue increasing

    double h = a.h;
    switch (mode) {
        case InterpolationMode::HslCw:
            h = a.h - u * cw;
            break;
        case InterpolationMode::HslCcw:
            h = a.h + u * ccw;
            break;
        case InterpolationMode::HslShortest:
            if (cw <= ccw) h = a.h - u * cw;
            else h = a.h + u * ccw;
            break;
        case InterpolationMode::HslLongest:
            // Equal endpoint hues: a full 360 degree clockwise sweep.
            if (cw >= ccw) h = a.h - u * (cw > 0.0 ? cw : 360.0);
            else h = a.h + u * ccw;
            break;
        default:
            break;
    }

    HslD out;
    out.h = normalize_hue(h);
    out.s = clamp01(lerp(a.s, b.s, u));
    out.l = clamp01(lerp(a.l, b.l, u));
    const uint8_t alpha = lerp_channel(c0.a, c1.a, u);
    return hsl_to_rgb(out, alpha);
}

[[nodiscard]] ColorRGBA interpolate(const ColorRGBA& c0, const ColorRGBA& c1,
                                    double u, InterpolationMode mode) noexcept {
    if (is_hsl_mode(mode)) return interpolate_hsl(c0, c1, u, mode);
    return interpolate_rgb_mode(c0, c1, u, mode);
}

// --- Bracketing search (no allocation, safe inside noexcept) -----------------

struct Bracket {
    bool has_lo{false};
    bool has_hi{false};
    double lo_pos{0.0};
    double hi_pos{0.0};
    std::size_t lo_idx{0};
    std::size_t hi_idx{0};
};

// Finds the colour stops bracketing `t`: the stop with the largest position
// <= t and the stop with the smallest position >= t. Ties resolve to the
// first stop at that position.
[[nodiscard]] Bracket find_bracket(const std::vector<ColorStop>& stops, double t) noexcept {
    Bracket b;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const double p = stops[i].position_0_1;
        if (p <= t) {
            if (!b.has_lo || p > b.lo_pos) {
                b.has_lo = true;
                b.lo_pos = p;
                b.lo_idx = i;
            }
        }
        if (p >= t) {
            if (!b.has_hi || p < b.hi_pos) {
                b.has_hi = true;
                b.hi_pos = p;
                b.hi_idx = i;
            }
        }
    }
    return b;
}

[[nodiscard]] double sample_opacity(const std::vector<OpacityStop>& stops, double t) noexcept {
    if (stops.empty()) return 1.0;

    bool has_lo = false, has_hi = false;
    double lo_pos = 0.0, hi_pos = 0.0;
    double lo_op = 1.0, hi_op = 1.0;

    for (const OpacityStop& s : stops) {
        const double p = s.position_0_1;
        const double o = static_cast<double>(s.opacity_0_1);
        if (p <= t && (!has_lo || p > lo_pos)) {
            has_lo = true;
            lo_pos = p;
            lo_op = o;
        }
        if (p >= t && (!has_hi || p < hi_pos)) {
            has_hi = true;
            hi_pos = p;
            hi_op = o;
        }
    }

    if (!has_lo) return has_hi ? clamp01(hi_op) : 1.0;
    if (!has_hi) return clamp01(lo_op);
    if (hi_pos <= lo_pos) return clamp01(lo_op);
    const double u = (t - lo_pos) / (hi_pos - lo_pos);
    return clamp01(lerp(lo_op, hi_op, u));
}

} // namespace

// --- Public: interpolation mode names ----------------------------------------

std::string_view interpolation_mode_name(InterpolationMode mode) noexcept {
    switch (mode) {
        case InterpolationMode::Linear:      return "Linear";
        case InterpolationMode::Reverse:     return "Reverse";
        case InterpolationMode::Cosine:      return "Cosine";
        case InterpolationMode::FlatStart:   return "FlatStart";
        case InterpolationMode::FlatMiddle:  return "FlatMiddle";
        case InterpolationMode::FlatEnd:     return "FlatEnd";
        case InterpolationMode::HslCw:       return "HslCw";
        case InterpolationMode::HslCcw:      return "HslCcw";
        case InterpolationMode::HslShortest: return "HslShortest";
        case InterpolationMode::HslLongest:  return "HslLongest";
    }
    return "Linear";
}

std::optional<InterpolationMode> parse_interpolation_mode(std::string_view text) {
    std::string key;
    key.reserve(text.size());
    for (char ch : text) {
        if (ch == ' ' || ch == '_' || ch == '-' || ch == '\t') continue;
        if (ch >= 'A' && ch <= 'Z') {
            key.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            key.push_back(ch);
        }
    }

    if (key == "linear") return InterpolationMode::Linear;
    if (key == "reverse") return InterpolationMode::Reverse;
    if (key == "cosine") return InterpolationMode::Cosine;
    if (key == "flatstart") return InterpolationMode::FlatStart;
    if (key == "flatmiddle") return InterpolationMode::FlatMiddle;
    if (key == "flatend") return InterpolationMode::FlatEnd;
    if (key == "hslcw") return InterpolationMode::HslCw;
    if (key == "hslccw") return InterpolationMode::HslCcw;
    if (key == "hslshortest") return InterpolationMode::HslShortest;
    if (key == "hsllongest") return InterpolationMode::HslLongest;
    return std::nullopt;
}

// --- Public: Colormap --------------------------------------------------------

ColorRGBA Colormap::sample(double value) const noexcept {
    // 1. Normalize the data value to t in [0, 1] over [data_min, data_max].
    double t = 0.0;
    const double lo = data_min;
    const double hi = data_max;
    if (hi > lo && !std::isnan(value)) {
        if (logarithmic) {
            const double lo_pos = (lo > 0.0) ? lo : std::numeric_limits<double>::min();
            if (hi > 0.0 && value > lo_pos) {
                const double l0 = std::log10(lo_pos);
                const double l1 = std::log10(hi);
                if (l1 > l0) t = (std::log10(value) - l0) / (l1 - l0);
            }
        } else {
            t = (value - lo) / (hi - lo);
        }
    }
    t = clamp01(t);

    if (color_stops.empty()) return ColorRGBA{0, 0, 0, 255};

    // 2. Colour lookup. `reversed` mirrors the colour position only; the
    //    opacity ramp stays tied to the data values.
    const double ct = reversed ? (1.0 - t) : t;
    const Bracket b = find_bracket(color_stops, ct);

    ColorRGBA color;
    if (!b.has_lo && !b.has_hi) {
        color = ColorRGBA{0, 0, 0, 255};
    } else if (!b.has_lo) {
        color = color_stops[b.hi_idx].color;   // below the first stop
    } else if (!b.has_hi) {
        color = color_stops[b.lo_idx].color;   // above the last stop
    } else if (b.lo_idx == b.hi_idx || b.lo_pos == b.hi_pos) {
        color = color_stops[b.lo_idx].color;
    } else {
        const double u = (ct - b.lo_pos) / (b.hi_pos - b.lo_pos);
        color = interpolate(color_stops[b.lo_idx].color, color_stops[b.hi_idx].color,
                            clamp01(u), interp);
    }

    // 3. Composite the independent opacity ramp into the alpha channel.
    const double opacity = sample_opacity(opacity_stops, t);
    const double alpha = static_cast<double>(color.a) * opacity;
    color.a = to_u8(alpha);
    return color;
}

// --- Public: LevelTable ------------------------------------------------------

void sort_levels(LevelTable& table) {
    std::stable_sort(table.levels.begin(), table.levels.end(),
                     [](const ContourLevel& a, const ContourLevel& c) { return a.z < c.z; });
}

} // namespace gs::core
