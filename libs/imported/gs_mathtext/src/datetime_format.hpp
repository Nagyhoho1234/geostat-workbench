#pragma once
// =============================================================================
//  gs_mathtext/datetime_format.hpp — ISO-8601:2004 serial Date/Time engine &
//  Format Builder parser (Task T-015, Spec Ch. 3, 28, 29).
//
//  Internal representation: serial days since 1899-12-30 00:00:00 UTC (Excel /
//  Surfer serial day epoch, fractional part = time of day). Supports proleptic
//  Gregorian ISO 8601:2004 including astronomical year 0 (1 BC), BC/AD, BCE/CE,
//  elapsed duration tokens [h], [mm], [ss], fractional seconds ss.0..ss.0000,
//  [$-xxxx] locale overrides, quoted/escaped literals, and "Invalid date".
// =============================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace gs::mathtext {

struct CivilDateTime {
    int32_t year{1900};    // Astronomical year: 1 = 1 AD, 0 = 1 BC, -1 = 2 BC
    uint8_t month{1};      // 1..12
    uint8_t day{1};        // 1..31
    uint8_t hour{0};       // 0..23
    uint8_t minute{0};     // 0..59
    uint8_t second{0};     // 0..59
    uint32_t microsecond{0}; // 0..999999
};

// Valid serial range (roughly -3652425 to +3652425 days: ~8000 BC to 12000 AD)
inline constexpr double kMinValidSerialDate = -3'652'425.0;
inline constexpr double kMaxValidSerialDate =  3'652'425.0;

[[nodiscard]] bool is_valid_serial_date(double serial_days) noexcept;

// Conversions between proleptic Gregorian (ISO 8601:2004 year 0) and serial days.
[[nodiscard]] std::optional<double> civil_to_serial(const CivilDateTime& dt) noexcept;
[[nodiscard]] std::optional<CivilDateTime> serial_to_civil(double serial_days) noexcept;

// Day of week: 0 = Sunday .. 6 = Saturday.
[[nodiscard]] int day_of_week(int32_t year, uint8_t month, uint8_t day) noexcept;

// Parses ISO-8601 ("YYYY-MM-DD[T| HH:MM:SS[.fff]]") or common M/d/yyyy hh:mm:ss AM/PM strings.
[[nodiscard]] std::optional<double> parse_datetime(std::string_view text) noexcept;

// Formats serial_days with Ch. 3 / Ch. 28 / Ch. 29 Date/Time Format Builder tokens:
//   yy, yyyy, M, MM, MMM, MMMM, MMMMM, d, dd, ddd, dddd,
//   h, hh, H, HH, [h], m, mm, [mm], ss, ss.0..ss.0000, [ss],
//   tt, TT, g, gg, ggg, G, GG, GGG, [$-xxxx], 'literal', \escaped
// Out-of-range or non-finite values return "Invalid date".
[[nodiscard]] std::string format_datetime(double serial_days, std::string_view format);

} // namespace gs::mathtext
