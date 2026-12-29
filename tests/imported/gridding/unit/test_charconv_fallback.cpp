// Portable from_chars: gs::core::from_chars must agree with the standard
// implementation.
//
// GW-ADAPT (D53): gs::core::from_chars now parses floating point with
// fast_float on every platform. The strtod-based fallback the upstream header
// used on Apple libc++ (validated against std::from_chars on every platform
// while it lived there) is kept below as an independent reference, so the
// fast_float path is checked against it everywhere, and against
// std::from_chars where floating-point std::from_chars is available (not on
// Apple: libc++ makes it available from macOS 26 only).

#include "gs/core/charconv.hpp"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cerrno>
#include <cfloat>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>
#include <system_error>
#include <type_traits>

#if defined(_WIN32)
#    include <locale.h>
#elif defined(__APPLE__) || defined(__FreeBSD__)
#    include <xlocale.h>
#else
#    include <locale.h>
#endif

#if defined(__APPLE__)
#    define GW_TEST_STD_FLOAT_FROM_CHARS 0
#else
#    define GW_TEST_STD_FLOAT_FROM_CHARS 1
#endif

namespace {

// ---- strtod reference (the former gs_core fallback) -------------------------------------
namespace ref {

constexpr bool is_digit(char c, bool hex) noexcept {
    return (c >= '0' && c <= '9') ||
           (hex && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')));
}

constexpr char lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

constexpr bool match_ci(const char* p, const char* last, const char* word) noexcept {
    for (; *word != '\0'; ++p, ++word) {
        if (p >= last || lower(*p) != *word) return false;
    }
    return true;
}

std::size_t scan_float(const char* first, const char* last, std::chars_format fmt, bool& special) noexcept {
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

#if defined(_WIN32)
double strtod_c(const char* s, char** end) {
    static const _locale_t loc = _create_locale(LC_ALL, "C");
    return _strtod_l(s, end, loc);
}
#else
double strtod_c(const char* s, char** end) {
    static const locale_t loc = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
    return strtod_l(s, end, loc);
}
#endif

template <class T>
std::from_chars_result from_chars(const char* first, const char* last, T& value,
                                  std::chars_format fmt = std::chars_format::general) {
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

}  // namespace ref

template <class T>
void check_against(const char* what, std::string_view s, std::chars_format fmt, T a,
                   const std::from_chars_result& ra, T b, const std::from_chars_result& rb) {
    INFO("input \"" << std::string(s) << "\" against " << what);
    CHECK(ra.ec == rb.ec);
    CHECK(ra.ptr - s.data() == rb.ptr - s.data());
    if (rb.ec == std::errc{}) {
        if (std::isnan(b)) {
            CHECK(std::isnan(a));
            CHECK(std::signbit(a) == std::signbit(b));
        } else {
            CHECK(std::bit_cast<std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>(a) ==
                  std::bit_cast<std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>(b));
        }
    }
    (void)fmt;
}

template <class T>
void expect_same(std::string_view s, std::chars_format fmt = std::chars_format::general) {
    T a = T(-12345);
    const auto ra = gs::core::from_chars(s.data(), s.data() + s.size(), a, fmt);
    if (ra.ec != std::errc{}) {
        INFO("input \"" << std::string(s) << "\"");
        CHECK(a == T(-12345));  // value left untouched on error
    }
    T r = T(-12345);
    const auto rr = ref::from_chars(s.data(), s.data() + s.size(), r, fmt);
    check_against("the strtod reference", s, fmt, a, ra, r, rr);
#if GW_TEST_STD_FLOAT_FROM_CHARS
    T b = T(-12345);
    const auto rb = std::from_chars(s.data(), s.data() + s.size(), b, fmt);
    check_against("std::from_chars", s, fmt, a, ra, b, rb);
#endif
}

}  // namespace

TEST_CASE("charconv: grammar and values match std::from_chars and the strtod reference", "[charconv]") {
    const std::vector<std::string> inputs = {
        "0", "-0", "1", "-1", "1.5", "2.8", "0.1", ".5", "5.", "-.5", "1e10", "1E-10",
        "1.25e+3", "1e", "1e+", "1ex", "12abc", "  1", "+1", "-", ".", "", "-+1",
        "inf", "-inf", "INF", "infinity", "Infinity", "infx", "nan", "-nan", "NaN(123)",
        "nan(", "nan()", "nan(abc_9)x", "1e400", "-1e400", "1e-400", "4.9e-324", "2.2250738585072011e-308",
        "1.7976931348623157e308", "123456789012345678901234567890", "0x1p3", "1,5", "3.14159265358979323846",
        "000123.4500", "1.e5", "9007199254740993",
    };
    for (const auto& s : inputs) {
        expect_same<double>(s);
        expect_same<float>(s);
    }
    for (const auto& s : std::vector<std::string>{"1.5", "1e5", "15", "1.", "e5"}) {
        expect_same<double>(s, std::chars_format::fixed);
        expect_same<double>(s, std::chars_format::scientific);
    }
    for (const auto& s : std::vector<std::string>{"1p3", "1.8p1", "ff", "-a.8", "0x10", "g", "1p", "1.p2"}) {
        expect_same<double>(s, std::chars_format::hex);
    }
    // long double goes through double.
    long double ld = 0.0L;
    const std::string_view lds = "2.5e-3";
    CHECK(gs::core::from_chars(lds.data(), lds.data() + lds.size(), ld).ec == std::errc{});
    CHECK(ld == static_cast<long double>(2.5e-3));
    // Round trip of random doubles through shortest to_chars.
    std::mt19937_64 rng(12345);
    for (int i = 0; i < 20000; ++i) {
        const double v = std::bit_cast<double>(rng());
        if (!std::isfinite(v)) continue;
        char buf[64];
        const auto r = std::to_chars(buf, buf + sizeof(buf), v);
        const std::string_view s(buf, static_cast<std::size_t>(r.ptr - buf));
        double back = 0.0;
        const auto rb = gs::core::from_chars(s.data(), s.data() + s.size(), back);
        INFO("input \"" << std::string(s) << "\"");
        CHECK(rb.ec == std::errc{});
        CHECK(std::bit_cast<std::uint64_t>(back) == std::bit_cast<std::uint64_t>(v));
        expect_same<double>(s);
    }
}

TEST_CASE("charconv fallback: independent of LC_NUMERIC", "[charconv]") {
    const std::string old = std::setlocale(LC_NUMERIC, nullptr);
    const bool switched = std::setlocale(LC_NUMERIC, "de_DE.UTF-8") != nullptr ||
                          std::setlocale(LC_NUMERIC, "German_Germany.1252") != nullptr;
    double v = 0.0;
    const std::string_view s = "1.5";
    const auto r = gs::core::from_chars(s.data(), s.data() + s.size(), v);
    std::setlocale(LC_NUMERIC, old.c_str());
    CHECK(r.ec == std::errc{});
    CHECK(r.ptr == s.data() + s.size());
    CHECK(v == 1.5);
    if (!switched) WARN("comma-decimal locale not available; ran in the C locale");
}

TEST_CASE("charconv: integer overloads forward to the standard library", "[charconv]") {
    int i = 0;
    const std::string_view s = "-42x";
    const auto r = gs::core::from_chars(s.data(), s.data() + s.size(), i);
    CHECK(r.ec == std::errc{});
    CHECK(i == -42);
    CHECK(r.ptr == s.data() + 3);
    unsigned u = 0;
    const std::string_view h = "ff";
    CHECK(gs::core::from_chars(h.data(), h.data() + h.size(), u, 16).ec == std::errc{});
    CHECK(u == 255u);
}
