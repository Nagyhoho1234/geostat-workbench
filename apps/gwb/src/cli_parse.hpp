#pragma once
// gwb option values: locale-independent, fully consumed, range-checked
// (Neon review N-18, N-20, N-24, N-58). from_chars ignores LC_NUMERIC,
// unlike strtod/atof (QCoreApplication sets the user's locale on Unix).
#include "gw/model/number_text.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace gwb {

// A finite number ("1.5", "-2e3"); nullopt for junk, trailing text, inf or nan.
inline std::optional<double> parse_double(std::string_view s) {
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    double d = 0.0;
    const auto r = gw::text::from_chars(s.data(), s.data() + s.size(), d);
    if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(d)) return std::nullopt;
    return d;
}

// An integer in [lo, hi]; nullopt for fractions, junk or out-of-range values.
template <class T = std::int64_t>
std::optional<T> parse_int(std::string_view s, T lo = std::numeric_limits<T>::min(),
                           T hi = std::numeric_limits<T>::max()) {
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    T v{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (s.empty() || r.ec != std::errc() || r.ptr != s.data() + s.size() || v < lo || v > hi) return std::nullopt;
    return v;
}

// Comma-separated finite numbers, min_count..max_count of them.
inline std::optional<std::vector<double>> parse_numbers(const std::string& s, std::size_t min_count,
                                                        std::size_t max_count) {
    std::vector<double> v;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        auto c = s.find(',', pos);
        if (c == std::string::npos) c = s.size();
        auto d = parse_double(std::string_view(s).substr(pos, c - pos));
        if (!d) return std::nullopt;
        v.push_back(*d);
        pos = c + 1;
    }
    if (v.size() < min_count || v.size() > max_count) return std::nullopt;
    return v;
}

// Comma-separated integers, min_count..max_count of them.
inline std::optional<std::vector<std::int64_t>> parse_integers(const std::string& s, std::size_t min_count,
                                                               std::size_t max_count) {
    std::vector<std::int64_t> v;
    std::size_t pos = 0;
    while (pos <= s.size()) {
        auto c = s.find(',', pos);
        if (c == std::string::npos) c = s.size();
        auto d = parse_int<std::int64_t>(std::string_view(s).substr(pos, c - pos));
        if (!d) return std::nullopt;
        v.push_back(*d);
        pos = c + 1;
    }
    if (v.size() < min_count || v.size() > max_count) return std::nullopt;
    return v;
}

}  // namespace gwb
