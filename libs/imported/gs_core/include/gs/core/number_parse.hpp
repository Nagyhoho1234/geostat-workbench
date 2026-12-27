#pragma once
// =============================================================================
//  gs_core/number_parse.hpp — Locale-independent floating-point parsing.
//
//  std::strtod / std::atof honour LC_NUMERIC: under a comma-decimal locale
//  (de_DE, hu_HU, ...) "1.5" parses as 1.0 and stops at '.'. File formats and
//  the expression language always use '.', so every text -> double conversion
//  goes through std::from_chars here instead.
//
//  parse_double_prefix() mimics the strtod() grammar so it can replace it
//  1:1 at existing call sites:
//    * leading C-locale whitespace is skipped;
//    * an optional '+' or '-' sign;
//    * decimal / scientific notation, "inf", "infinity", "nan", "nan(...)"
//      (case-insensitive, as std::from_chars general format accepts them);
//    * hexadecimal floats with a "0x"/"0X" prefix;
//    * on overflow the result is +/-HUGE_VAL and on underflow +/-0.0, with
//      out_of_range set (strtod's ERANGE).
//  When nothing could be parsed, ok is false, value is 0.0 and consumed is 0.
// =============================================================================

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include "gs/core/charconv.hpp"

namespace gs::core {

struct ParsedDouble {
    double value{0.0};
    std::size_t consumed{0};   // characters consumed from the input (strtod endptr)
    bool ok{false};            // false: no conversion could be performed
    bool out_of_range{false};  // true: overflow (+/-HUGE_VAL) or underflow (+/-0)
};

namespace number_parse_detail {

[[nodiscard]] constexpr bool is_c_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

// For a token std::from_chars reported as out of range, decides whether it
// overflowed (true) or underflowed (false) from its decimal (or binary for hex)
// exponent and mantissa digit layout.
[[nodiscard]] inline bool overflowed(const char* b, const char* e, bool hex) noexcept {
    const char exp_ch_lo = hex ? 'p' : 'e';
    const char exp_ch_hi = hex ? 'P' : 'E';
    long long int_digits = 0;     // significant digits before the radix point
    long long lead_zeros = 0;     // zeros after the radix point before first nonzero
    bool seen_nonzero = false;
    bool after_dot = false;
    const char* p = b;
    for (; p < e; ++p) {
        const char c = *p;
        if (c == '.') { after_dot = true; continue; }
        if (c == exp_ch_lo || c == exp_ch_hi) break;
        const bool digit = (c >= '0' && c <= '9') ||
                           (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
        if (!digit) break;
        if (!seen_nonzero) {
            if (c == '0') {
                if (after_dot) ++lead_zeros;
                continue;
            }
            seen_nonzero = true;
        }
        if (!after_dot) ++int_digits;
    }
    long long exp = 0;
    if (p < e && (*p == exp_ch_lo || *p == exp_ch_hi)) {
        ++p;
        bool neg = false;
        if (p < e && (*p == '+' || *p == '-')) { neg = (*p == '-'); ++p; }
        for (; p < e && *p >= '0' && *p <= '9'; ++p) {
            if (exp < 1000000000LL) exp = exp * 10 + (*p - '0');
        }
        if (neg) exp = -exp;
    }
    if (!seen_nonzero) return false;
    // Magnitude ~ base^(position of first significant digit + exponent).
    const long long scale = hex ? 4 : 1; // a hex digit is 4 binary orders
    const long long lead_pos = int_digits > 0 ? (int_digits - 1) * scale : -(lead_zeros + 1) * scale;
    return lead_pos + exp > 0;
}

} // namespace number_parse_detail

// strtod-compatible, locale-independent prefix parser (see file header).
[[nodiscard]] inline ParsedDouble parse_double_prefix(std::string_view s) noexcept {
    using number_parse_detail::is_c_space;
    ParsedDouble r;
    std::size_t i = 0;
    while (i < s.size() && is_c_space(s[i])) ++i;
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        neg = (s[i] == '-');
        ++i;
    }
    // from_chars accepts its own '-', so a second sign ("+-1", "--1") must be
    // rejected explicitly to match strtod.
    if (i >= s.size() || s[i] == '+' || s[i] == '-') return r;

    const char* first = s.data() + i;
    const char* last = s.data() + s.size();
    double v = 0.0;
    std::from_chars_result res{first, std::errc::invalid_argument};
    bool hex = false;
    if (last - first > 2 && first[0] == '0' && (first[1] == 'x' || first[1] == 'X') &&
        first[2] != '-' && first[2] != '+') {
        res = gs::core::from_chars(first + 2, last, v, std::chars_format::hex);
        // "0x" not followed by hex digits: strtod parses just the "0".
        hex = (res.ec != std::errc::invalid_argument);
    }
    if (!hex) {
        res = gs::core::from_chars(first, last, v, std::chars_format::general);
    }
    if (res.ec == std::errc::invalid_argument) return r;
    if (res.ec == std::errc::result_out_of_range) {
        r.out_of_range = true;
        const char* tok_begin = hex ? first + 2 : first;
        v = number_parse_detail::overflowed(tok_begin, res.ptr, hex) ? HUGE_VAL : 0.0;
    }
    r.value = neg ? -v : v;
    r.consumed = static_cast<std::size_t>(res.ptr - s.data());
    r.ok = true;
    return r;
}

// Drop-in replacement for std::strtod(s, &end) without locale dependence.
// `consumed` (optional) receives the number of characters parsed (0 on failure).
[[nodiscard]] inline double c_strtod(std::string_view s, std::size_t* consumed = nullptr) noexcept {
    const ParsedDouble r = parse_double_prefix(s);
    if (consumed != nullptr) *consumed = r.consumed;
    return r.value;
}

// Parses the whole of `s` (after optional surrounding C-locale whitespace) as
// a double. Returns false if the text is empty, malformed or has trailing junk.
// Out-of-range values are accepted with strtod's HUGE_VAL / 0 result unless
// reject_out_of_range is set.
[[nodiscard]] inline bool parse_double_full(std::string_view s, double& out,
                                            bool reject_out_of_range = false) noexcept {
    const ParsedDouble r = parse_double_prefix(s);
    if (!r.ok) return false;
    if (reject_out_of_range && r.out_of_range) return false;
    std::size_t i = r.consumed;
    while (i < s.size() && number_parse_detail::is_c_space(s[i])) ++i;
    if (i != s.size()) return false;
    out = r.value;
    return true;
}

} // namespace gs::core
