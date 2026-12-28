// number_text.hpp — numbers as text, independent of the C locale.
//
// snprintf("%g") follows LC_NUMERIC: under a comma-decimal locale it writes
// "0,5", which GSLIB, GeoEAS readers and the .par parsers cannot read
// (review N-18). Every number written to a file or to a machine-read note goes
// through these helpers, built on std::to_chars (never locale-dependent).
#pragma once

#include <algorithm>
#include <charconv>
#include <string>

namespace gw::text {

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
