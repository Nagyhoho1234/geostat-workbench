#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "datetime_format.hpp"

#include <limits>

using namespace gs::mathtext;

TEST_CASE("T-015: ISO-8601:2004 serial round-trip including year 0 (1 BC) and leap years", "[t015]") {
    // 1900-01-01 = serial day 2 (1899-12-30 epoch)
    auto s_epoch = civil_to_serial({1899, 12, 30, 0, 0, 0, 0});
    REQUIRE(s_epoch.has_value());
    REQUIRE(*s_epoch == Catch::Approx(0.0));

    // Modern date/time with fractional seconds
    CivilDateTime dt{2026, 12, 21, 14, 35, 42, 750000};
    auto ser = civil_to_serial(dt);
    REQUIRE(ser.has_value());
    auto back = serial_to_civil(*ser);
    REQUIRE(back.has_value());
    REQUIRE(back->year == 2026);
    REQUIRE(back->month == 12);
    REQUIRE(back->day == 21);
    REQUIRE(back->hour == 14);
    REQUIRE(back->minute == 35);
    REQUIRE(back->second == 42);
    REQUIRE(back->microsecond == 750000);

    // Astronomical year 0 (1 BC, leap year in ISO 8601:2004!)
    auto y0_leap = civil_to_serial({0, 2, 29, 12, 0, 0, 0});
    REQUIRE(y0_leap.has_value());
    auto y0_back = serial_to_civil(*y0_leap);
    REQUIRE(y0_back.has_value());
    REQUIRE(y0_back->year == 0);
    REQUIRE(y0_back->month == 2);
    REQUIRE(y0_back->day == 29);

    // Year -1 (2 BC) is not leap
    REQUIRE_FALSE(civil_to_serial({-1, 2, 29, 0, 0, 0, 0}).has_value());
}

TEST_CASE("T-015: Format Builder tokens, eras (BC/AD/BCE/CE), elapsed durations, fractional sec, locales", "[t015]") {
    auto s = civil_to_serial({2026, 12, 21, 14, 5, 9, 123400});
    REQUIRE(s.has_value());

    REQUIRE(format_datetime(*s, "yyyy-MM-dd HH:mm:ss") == "2026-12-21 14:05:09");
    REQUIRE(format_datetime(*s, "M/d/yy h:mm:ss.0000 TT") == "12/21/26 2:05:09.1234 PM");
    REQUIRE(format_datetime(*s, "dddd, MMMM dd, yyyy hh:mm tt") == "Monday, December 21, 2026 02:05 pm");
    REQUIRE(format_datetime(*s, "MMMMM ddd") == "D Mon");
    REQUIRE(format_datetime(*s, "'Date:' yyyy\\-MM") == "Date: 2026-12");

    // Locale override [$-407] German
    REQUIRE(format_datetime(*s, "[$-407]dddd, dd. MMMM yyyy") == "Montag, 21. Dezember 2026");

    // Era formatting for year 0 (1 BC / 1 BCE) and year 2026 (2026 AD / 2026 CE)
    auto y0 = civil_to_serial({0, 7, 4, 0, 0, 0, 0});
    REQUIRE(y0.has_value());
    REQUIRE(format_datetime(*y0, "yyyy GG") == "0001 BC");
    REQUIRE(format_datetime(*y0, "yyyy GGG") == "0001 BCE");
    REQUIRE(format_datetime(*y0, "yyyy gg") == "0001 bc");
    REQUIRE(format_datetime(*s, "yyyy GG") == "2026 AD");
    REQUIRE(format_datetime(*s, "yyyy G") == "2026 CE");

    // Elapsed duration tokens [h], [mm], [ss]
    const double dur = 2.5; // 60 hours = 3600 minutes = 216000 seconds
    REQUIRE(format_datetime(dur, "[h]:mm:ss") == "60:00:00");
    REQUIRE(format_datetime(dur, "[mm]") == "3600");
    REQUIRE(format_datetime(dur, "[ss]") == "216000");

    // Invalid date fallback
    REQUIRE(format_datetime(std::numeric_limits<double>::quiet_NaN(), "yyyy-MM-dd") == "Invalid date");
    REQUIRE(format_datetime(1e12, "yyyy-MM-dd") == "Invalid date");
}

TEST_CASE("T-015: parse_datetime ISO-8601 and US M/d/yyyy AM/PM strings", "[t015]") {
    auto s1 = parse_datetime("2014-02-02T00:00:00");
    auto s2 = parse_datetime("02/02/2014 12:00:00 AM");
    REQUIRE(s1.has_value());
    REQUIRE(s2.has_value());
    REQUIRE(*s1 == Catch::Approx(*s2));

    auto s3 = parse_datetime("02/02/2014 02:30:15 PM");
    REQUIRE(s3.has_value());
    REQUIRE(format_datetime(*s3, "yyyy-MM-dd HH:mm:ss") == "2014-02-02 14:30:15");
}

TEST_CASE("T-015: parse_datetime rejects out-of-range fields before uint8_t narrowing",
          "[t015][f01]") {
    // 257 would wrap to 1 if cast to uint8_t before validation.
    REQUIRE_FALSE(parse_datetime("2025-257-257").has_value());
    REQUIRE_FALSE(parse_datetime("2025-257-01").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-257").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-01T256:00:00").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-01T00:256:00").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-01T00:00:256").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-01T-1:00:00").has_value());
    REQUIRE_FALSE(parse_datetime("2025-01-01T12:00:00.-5").has_value());

    // US M/d/yyyy and 12-hour AM/PM bounds.
    REQUIRE_FALSE(parse_datetime("257/257/2025").has_value());
    REQUIRE_FALSE(parse_datetime("02/02/2014 268:00:00 AM").has_value());
    REQUIRE_FALSE(parse_datetime("02/02/2014 02:256:00 PM").has_value());
    REQUIRE_FALSE(parse_datetime("02/02/2014 02:00:256 PM").has_value());
    REQUIRE_FALSE(parse_datetime("02/02/2014 13:00:00 PM").has_value());
    REQUIRE_FALSE(parse_datetime("02/02/2014 0:00:00 AM").has_value());
}
