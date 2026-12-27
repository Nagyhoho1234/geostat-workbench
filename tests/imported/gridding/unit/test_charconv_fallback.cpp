// Portable from_chars: the strtod-based fallback used on toolchains without
// floating-point std::from_chars (Apple libc++ <= 16) must agree with the
// standard implementation. The fallback is forced here so it is exercised on
// every platform, and compared against std::from_chars where that exists.
#define GS_FORCE_FROM_CHARS_FALLBACK 1
#include "gs/core/charconv.hpp"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>
#include <system_error>
#include <type_traits>

static_assert(GS_FROM_CHARS_NEEDS_FALLBACK == 1);

namespace {

#if !(defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000)
template <class T>
void expect_same(std::string_view s, std::chars_format fmt = std::chars_format::general) {
    T a = T(-12345), b = T(-12345);
    const auto ra = gs::core::from_chars(s.data(), s.data() + s.size(), a, fmt);
    const auto rb = std::from_chars(s.data(), s.data() + s.size(), b, fmt);
    INFO("input \"" << std::string(s) << "\"");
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
    } else {
        CHECK(a == T(-12345));  // value left untouched on error
    }
}
#endif

}  // namespace

TEST_CASE("charconv fallback: grammar and values match std::from_chars", "[charconv]") {
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
    SKIP("no reference std::from_chars for floating point on this standard library");
#else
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
    // Round trip of random doubles through shortest to_chars.
    std::mt19937_64 rng(12345);
    for (int i = 0; i < 20000; ++i) {
        const double v = std::bit_cast<double>(rng());
        if (!std::isfinite(v)) continue;
        char buf[64];
        const auto r = std::to_chars(buf, buf + sizeof(buf), v);
        expect_same<double>(std::string_view(buf, static_cast<std::size_t>(r.ptr - buf)));
    }
#endif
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
