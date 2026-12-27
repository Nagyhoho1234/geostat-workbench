#pragma once
// =============================================================================
//  gs_mathtext/label_format.hpp — Numeric / DMS / text label formatting engine
//  (Task T-014, Spec Ch. 29 "Label Properties").
//
//  Provides the LabelFormat description shared by map axes, contour labels,
//  legends, color scales and worksheet cells, together with format_label()
//  which renders a value according to:
//    * Fixed          — dd.dd with a fixed number of decimal digits
//    * Exponential    — d.ddE+dd (mantissa decimal digits configurable)
//    * Compact        — fixed or exponential, whichever form is shorter
//    * DMS (Lat/long) — the 9 Ch. 29 presets (ddmmss / ddmm.mm / d.dd with
//                       upper/lower hemisphere suffix or signed degrees)
//    * Text           — unformatted text
//  plus the shared options: Decimal digits, Significant digits, Thousands,
//  Absolute value, Trim exponent zeros, Prefix and Suffix.
//
//  All formatting is locale-independent (std::to_chars, "C" decimal point),
//  honoring the Doc 02 §4.4 canonical locale-invariance invariant.
//
//  Cache-key note: format_label() is pure with respect to (value, fmt); the
//  implementation holds no mutable global state and is therefore thread-safe.
// =============================================================================

#include <cstdint>
#include <string>
#include <string_view>

namespace gs::mathtext {

// --- Label type (Ch. 29 "Type") ----------------------------------------------
enum class LabelType : uint8_t {
    Fixed,        // dd.dd                              (Decimal digits)
    Exponential,  // d.ddE+dd                           (Decimal digits)
    Compact,      // fixed or exponential, fewer digits (Significant digits)
    DateTime,     // date/time Format Builder string    (T-015 engine)
    Dms,          // DMS (Lat/long)                     (DMS Format presets)
    Text          // unformatted text
};

// --- The 9 DMS presets of Ch. 29 (samples use longitude -105.2250) ------------
enum class DmsFormat : uint8_t {
    DDMMSS_E,    // ddmmss E     -> "105 13 30 W"
    DDMMSS_e,    // ddmmss e     -> "105 13 30 w"
    DDMMSSss_E,  // ddmmss.ss E  -> "105 13 30.0 W"
    DDMMSSss_e,  // ddmmss.ss e  -> "105 13 30.0 w"
    DDMMmm_E,    // ddmm.mm E    -> "105 13.5 W"
    DDMMmm_e,    // ddmm.mm e    -> "105 13.5 w"
    DDd,         // d.dd         -> "-105.2"
    DDd_E,       // d.dd E       -> "105.2 W"
    DDd_e        // d.dd e       -> "105.2 w"
};

// Hemisphere axis used by the E/e DMS presets: longitude -> E/W, latitude -> N/S.
enum class DmsAxis : uint8_t {
    Longitude,
    Latitude
};

// --- Label format description --------------------------------------------------
struct LabelFormat {
    LabelType type{LabelType::Fixed};

    // Fixed / Exponential / DMS-applicable decimal digits (clamped to 0..15).
    uint8_t decimal_digits{2};

    // Compact: total significant digits, digits before and after the decimal
    // (clamped to 1..17).
    uint8_t significant_digits{3};

    bool thousands{false};             // "1,234,567.89"
    bool absolute_value{false};        // drop the minus sign
    bool trim_exponent_zeros{false};   // 1.9E+03 -> 1.9E+3

    DmsFormat dms_format{DmsFormat::DDMMSS_E};
    DmsAxis   dms_axis{DmsAxis::Longitude};
    bool dms_use_symbols{false};               // ° ' " after D, M, S
    bool dms_embed_space{false};               // spaces after symbols / before hemisphere
    bool dms_suppress_leading_zeros{false};    // 005 05 05 -> 5 5 5
    bool dms_suppress_trailing_zeros{false};   // 30.0 -> 30

    std::string datetime_format;       // Date/Time Format Builder string (T-015)
    std::string prefix;                // text placed before each label
    std::string suffix;                // text placed after each label
};

// --- Formatting -----------------------------------------------------------------

// Formats a numeric label according to `fmt`.
//  * Non-finite inputs render as "NaN", "Inf" / "-Inf" (bare, no affixes).
//  * Negative zero after rounding renders without a minus sign.
//  * `prefix` / `suffix` are applied verbatim around the rendered body.
//  * LabelType::Text renders the shortest round-trip representation of `val`.
//  * LabelType::DateTime falls back to the shortest representation; the
//    date/time string itself is rendered by the T-015 datetime_format engine.
[[nodiscard]] std::string format_label(double val, const LabelFormat& fmt);

// Formats already-textual label content (LabelType::Text and attribute
// templates): the text is placed verbatim between `prefix` and `suffix`.
// For non-Text formats the text is returned affixed verbatim as well, since a
// non-numeric string cannot be converted to any numeric representation here.
[[nodiscard]] std::string format_label(std::string_view text, const LabelFormat& fmt);

// Convenience: does this DMS preset carry a hemisphere suffix?
[[nodiscard]] constexpr bool dms_has_hemisphere(DmsFormat f) noexcept {
    return f != DmsFormat::DDd;
}

// Convenience: lowercase hemisphere letter (w/n/e/s) for the `_e` presets.
[[nodiscard]] constexpr bool dms_lowercase_hemisphere(DmsFormat f) noexcept {
    return f == DmsFormat::DDMMSS_e || f == DmsFormat::DDMMSSss_e ||
           f == DmsFormat::DDMMmm_e  || f == DmsFormat::DDd_e;
}

} // namespace gs::mathtext
