#pragma once
// =============================================================================
//  gs_core/charconv.hpp — portable std::from_chars
//
//  gs::core::from_chars(first, last, value[, fmt | base]) behaves exactly like
//  std::from_chars for every arithmetic type. Integers always forward to the
//  standard library. Floating-point values forward too, except on standard
//  libraries that do not implement floating-point from_chars (Apple's libc++
//  in Xcode <= 16 declares those overloads deleted); there a strict
//  reimplementation is used:
//
//    * the token is scanned with the from_chars grammar (no leading
//      whitespace, no '+', optional '-', decimal/scientific digits, "inf",
//      "infinity", "nan", "nan(...)", or hex digits for chars_format::hex
//      without a "0x" prefix), so ptr and invalid_argument match the standard;
//    * the scanned token is converted with strtod in the "C" locale, so the
//      result is correctly rounded and independent of LC_NUMERIC;
//    * overflow/underflow report result_out_of_range and leave value
//      unmodified, as the standard requires.
//
//  Call sites use gs::core::from_chars instead of std::from_chars so that the
//  code base builds with every supported toolchain.
//  GS_FORCE_FROM_CHARS_FALLBACK=1 selects the fallback everywhere (tests).
// =============================================================================

#include <cerrno>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <system_error>
#include <type_traits>
#include <cstddef>

#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
#    define GS_FROM_CHARS_NEEDS_FALLBACK 1
#elif defined(GS_FORCE_FROM_CHARS_FALLBACK) && GS_FORCE_FROM_CHARS_FALLBACK
#    define GS_FROM_CHARS_NEEDS_FALLBACK 1
#else
#    define GS_FROM_CHARS_NEEDS_FALLBACK 0
#endif

#if GS_FROM_CHARS_NEEDS_FALLBACK
#    if defined(_WIN32)
#        include <locale.h>
#    elif defined(__APPLE__) || defined(__FreeBSD__)
#        include <xlocale.h>
#    else
#        include <locale.h>
#    endif
#endif

namespace gs::core {

#if GS_FROM_CHARS_NEEDS_FALLBACK
namespace charconv_detail {

[[nodiscard]] constexpr bool is_digit(char c, bool hex) noexcept {
    return (c >= '0' && c <= '9') ||
           (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
}

[[nodiscard]] constexpr char lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] constexpr bool match_ci(const char* p, const char* last, const char* word) noexcept {
    for (; *word != '\0'; ++p, ++word) {
        if (p >= last || lower(*p) != *word) return false;
    }
    return true;
}

// Length of the longest prefix of [first, last) that std::from_chars would
// consume for the given format (sign excluded), or 0 when nothing matches.
// special is set for inf/nan tokens.
[[nodiscard]] inline std::size_t scan_float(const char* first, const char* last,
                                            std::chars_format fmt, bool& special) noexcept {
    special = false;
    const char* p = first;
    if (fmt != std::chars_format::hex) {
        if (match_ci(p, last, "inf")) {
            special = true;
            return match_ci(p, last, "infinity") ? 8u : 3u;
        }
        if (match_ci(p, last, "nan")) {
            special = true;
            const char* q = p + 3;
            if (q < last && *q == '(') {
                const char* r = q + 1;
                while (r < last && (is_digit(*r, true) || *r == '_' ||
                                    (*r >= 'g' && *r <= 'z') || (*r >= 'G' && *r <= 'Z'))) {
                    ++r;
                }
                if (r < last && *r == ')') return static_cast<std::size_t>(r + 1 - first);
            }
            return 3u;
        }
    }
    const bool hex = (fmt == std::chars_format::hex);
    std::size_t mantissa_digits = 0;
    while (p < last && is_digit(*p, hex)) { ++p; ++mantissa_digits; }
    if (p < last && *p == '.') {
        const char* q = p + 1;
        std::size_t frac = 0;
        while (q < last && is_digit(*q, hex)) { ++q; ++frac; }
        if (mantissa_digits + frac > 0) {
            p = q;
            mantissa_digits += frac;
        }
    }
    if (mantissa_digits == 0) return 0;
    const bool allow_exp = (fmt != std::chars_format::fixed);
    const bool need_exp = (fmt == std::chars_format::scientific);
    const char e_lo = hex ? 'p' : 'e';
    const char e_hi = hex ? 'P' : 'E';
    bool have_exp = false;
    if (allow_exp && p < last && (*p == e_lo || *p == e_hi)) {
        const char* q = p + 1;
        if (q < last && (*q == '+' || *q == '-')) ++q;
        if (q < last && *q >= '0' && *q <= '9') {
            while (q < last && *q >= '0' && *q <= '9') ++q;
            p = q;
            have_exp = true;
        }
    }
    if (need_exp && !have_exp) return 0;
    return static_cast<std::size_t>(p - first);
}

#    if defined(_WIN32)
inline _locale_t c_locale() {
    static const _locale_t loc = _create_locale(LC_ALL, "C");
    return loc;
}
inline double strtod_c(const char* s, char** end) { return _strtod_l(s, end, c_locale()); }
#    else
inline locale_t c_locale() {
    static const locale_t loc = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
    return loc;
}
inline double strtod_c(const char* s, char** end) { return strtod_l(s, end, c_locale()); }
#    endif

template <class T>
std::from_chars_result from_chars_float(const char* first, const char* last, T& value,
                                        std::chars_format fmt) {
    const char* p = first;
    const bool neg = (p < last && *p == '-');
    if (neg) ++p;
    bool special = false;
    const std::size_t n = scan_float(p, last, fmt, special);
    if (n == 0) return {first, std::errc::invalid_argument};

    std::string buf;
    buf.reserve(n + 4);
    if (neg) buf.push_back('-');
    if (fmt == std::chars_format::hex) buf.append("0x");
    buf.append(p, n);
    errno = 0;
    char* end = nullptr;
    const double d = strtod_c(buf.c_str(), &end);
    if (end != buf.c_str() + buf.size()) return {first, std::errc::invalid_argument};
    const std::from_chars_result ok{p + n, std::errc{}};
    const std::from_chars_result range{p + n, std::errc::result_out_of_range};
    if (!special) {
        // strtod also flags representable subnormals with ERANGE; only a
        // result that became 0 or infinity is out of range for from_chars.
        if (errno == ERANGE && (d == 0.0 || !std::isfinite(d))) return range;
    }
    if constexpr (std::is_same_v<T, float>) {
        const float f = static_cast<float>(d);
        if (!special && ((d != 0.0 && f == 0.0f) ||
                         (std::isfinite(d) && std::fabs(d) > static_cast<double>(FLT_MAX)))) {
            return range;
        }
        value = f;
    } else {
        value = static_cast<T>(d);
    }
    return ok;
}

}  // namespace charconv_detail
#endif  // GS_FROM_CHARS_NEEDS_FALLBACK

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
#if GS_FROM_CHARS_NEEDS_FALLBACK
    if constexpr (std::is_same_v<T, long double>) {
        double d = 0.0;
        const auto r = charconv_detail::from_chars_float(first, last, d, fmt);
        if (r.ec == std::errc{}) value = d;
        return r;
    } else {
        return charconv_detail::from_chars_float(first, last, value, fmt);
    }
#else
    return std::from_chars(first, last, value, fmt);
#endif
}

}  // namespace gs::core
