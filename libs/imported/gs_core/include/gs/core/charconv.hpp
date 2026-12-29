#pragma once
// =============================================================================
//  gs_core/charconv.hpp — portable std::from_chars
//
//  gs::core::from_chars(first, last, value[, fmt | base]) behaves exactly like
//  std::from_chars for every arithmetic type. Integers always forward to the
//  standard library.
//
//  GW-ADAPT (D53): floating-point values are parsed with fast_float
//  (third_party/fast_float, MIT / Apache-2.0 / BSL-1.0) on every platform
//  instead of std::from_chars. Apple's libc++ marks floating-point
//  std::from_chars as available only from macOS 26, so calling it pins the
//  deployment target there; fast_float is header-only and has no runtime
//  requirement. The upstream strtod-based fallback is gone (its reference
//  role moved into tests/imported/gridding/unit/test_charconv_fallback.cpp).
//  fast_float follows the std::from_chars grammar for the four standard
//  formats (no leading whitespace, no '+', optional '-', decimal/scientific
//  digits, "inf", "infinity", "nan", "nan(...)", hex digits without "0x" for
//  chars_format::hex), is correctly rounded and ignores LC_NUMERIC. The one
//  difference, that fast_float stores +-inf/0 on result_out_of_range, is
//  hidden here: as the standard requires, value is left unmodified on any
//  error. long double is parsed as double.
//
//  Call sites use gs::core::from_chars instead of std::from_chars so that the
//  code base builds with every supported toolchain and deployment target.
// =============================================================================

// The upstream header's includes are kept: call sites may rely on them.
#include <cerrno>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <system_error>
#include <type_traits>
#include <cstddef>

#include <fast_float/fast_float.h>

namespace gs::core {

namespace charconv_detail {

[[nodiscard]] constexpr fast_float::chars_format to_fast_float(std::chars_format fmt) noexcept {
    if (fmt == std::chars_format::hex) return fast_float::chars_format::hex;
    const bool sci = (fmt & std::chars_format::scientific) == std::chars_format::scientific;
    const bool fix = (fmt & std::chars_format::fixed) == std::chars_format::fixed;
    if (sci && fix) return fast_float::chars_format::general;
    return sci ? fast_float::chars_format::scientific : fast_float::chars_format::fixed;
}

template <class T>
std::from_chars_result from_chars_float(const char* first, const char* last, T& value,
                                        std::chars_format fmt) noexcept {
    T parsed{};
    const auto r = fast_float::from_chars(first, last, parsed, to_fast_float(fmt));
    if (r.ec == std::errc{}) value = parsed;
    return {r.ptr, r.ec};
}

}  // namespace charconv_detail

// Integer overloads: always the standard library.
template <class T>
    requires std::is_integral_v<T>
inline std::from_chars_result from_chars(const char* first, const char* last, T& value,
                                         int base = 10) {
    return std::from_chars(first, last, value, base);
}

// Floating-point overloads.
template <class T>
    requires std::is_floating_point_v<T>
inline std::from_chars_result from_chars(const char* first, const char* last, T& value,
                                         std::chars_format fmt = std::chars_format::general) {
    if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>) {
        return charconv_detail::from_chars_float(first, last, value, fmt);
    } else {
        double d = 0.0;
        const auto r = charconv_detail::from_chars_float(first, last, d, fmt);
        if (r.ec == std::errc{}) value = static_cast<T>(d);
        return r;
    }
}

}  // namespace gs::core
