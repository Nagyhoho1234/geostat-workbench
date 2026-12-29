// number_text.hpp — numbers as text, independent of the C locale.
//
// snprintf("%g") follows LC_NUMERIC: under a comma-decimal locale it writes
// "0,5", which GSLIB, GeoEAS readers and the .par parsers cannot read
// (review N-18). Every number written to a file or to a machine-read note goes
// through these helpers, built on std::to_chars (never locale-dependent).
// Numbers read from text go through from_chars below.
#pragma once

#include <algorithm>
#include <charconv>
#include <string>

#include "gs/core/charconv.hpp"

namespace gw::text {

// std::from_chars for double, same grammar, errors and end pointer (no leading
// whitespace or '+', value left unchanged on error), independent of the locale.
// Implemented with fast_float through gs::core::from_chars, because Apple's
// libc++ provides floating-point std::from_chars only from macOS 26 (D53).
// Use it instead of std::from_chars for every floating-point parse.
inline std::from_chars_result from_chars(const char* first, const char* last, double& value) {
    return gs::core::from_chars(first, last, value);
}

// Like printf("%.<precision>g") (precision clamped to 1..40). precision <= 0
// writes the shortest text that reads back as the same double (D-17).
// Writes into [first, last) and returns one past the last character written;
// 64 bytes always suffice.
inline char* write_number(char* first, char* last, double v, int precision) noexcept {
    const auto r = precision <= 0
                       ? std::to_chars(first, last, v)
                       : std::to_chars(first, last, v, std::chars_format::general, std::min(precision, 40));
    return r.ptr;
}

inline void append_number(std::string& out, double v, int precision) {
    char buf[64];
    out.append(buf, write_number(buf, buf + sizeof buf, v, precision));
}

[[nodiscard]] inline std::string format_number(double v, int precision) {
    char buf[64];
    return std::string(buf, write_number(buf, buf + sizeof buf, v, precision));
}

}  // namespace gw::text
