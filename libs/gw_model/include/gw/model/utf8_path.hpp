// utf8_path.hpp — paths as UTF-8 text.
//
// path::string() and generic_string() convert through the ANSI code page on
// Windows: characters outside it throw or come out as invalid bytes (review
// N-49, N-53). Every user path that becomes text, or text that becomes a
// path, goes through these helpers instead.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace gw {

[[nodiscard]] inline std::string utf8_of(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// Forward slashes on every platform.
[[nodiscard]] inline std::string generic_utf8_of(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

[[nodiscard]] inline std::filesystem::path path_from_utf8(std::string_view s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

}  // namespace gw
