// =============================================================================
//  tests/unit/test_t-014.cpp — LabelFormat engine unit tests
//  (Task T-014, Spec Ch. 29 "Label Properties").
//
//  Verification gate:
//    * all 9 DMS presets
//    * trim exponent zeros
//    * thousands
//    * absolute value
//    * prefix / suffix
// =============================================================================

#include <label_format.hpp>
#include <datetime_format.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <string_view>

using namespace gs::mathtext;

namespace {

LabelFormat fixed2() {
    LabelFormat f;
    f.type = LabelType::Fixed;
    f.decimal_digits = 2;
    return f;
}

LabelFormat exp2() {
    LabelFormat f;
    f.type = LabelType::Exponential;
    f.decimal_digits = 2;
    return f;
}

LabelFormat compact(int sig) {
    LabelFormat f;
    f.type = LabelType::Compact;
    f.significant_digits = static_cast<uint8_t>(sig);
    return f;
}

LabelFormat dms(DmsFormat fmt) {
    LabelFormat f;
    f.type = LabelType::Dms;
    f.dms_format = fmt;
    f.decimal_digits = 1;  // matches the Ch. 29 sample table (-105.2250)
    return f;
}

constexpr const char* kDegree = "\xC2\xB0";

}  // namespace

// ----------------------------------------------------------------------------
//  Fixed
// ----------------------------------------------------------------------------
TEST_CASE("Fixed format pads decimal digits", "[t014][label]") {
    REQUIRE(format_label(1998.0, fixed2()) == "1998.00");

    LabelFormat f3 = fixed2();
    f3.decimal_digits = 3;
    REQUIRE(format_label(1998.0, f3) == "1998.000");

    f3.decimal_digits = 0;
    REQUIRE(format_label(2.5, f3) == "2");
    REQUIRE(format_label(3.5, f3) == "4");

    REQUIRE(format_label(-12.345, fixed2()) == "-12.35");
    REQUIRE(format_label(0.0, fixed2()) == "0.00");
    REQUIRE(format_label(-0.001, fixed2()) == "0.00");  // no "-0.00"
}

// ----------------------------------------------------------------------------
//  Exponential + Trim exponent zeros
// ----------------------------------------------------------------------------
TEST_CASE("Exponential format renders d.ddE+dd", "[t014][label]") {
    REQUIRE(format_label(1998.0, exp2()) == "1.99E+03");
    REQUIRE(format_label(0.00213, exp2()) == "2.13E-03");
    REQUIRE(format_label(-1998.0, exp2()) == "-1.99E+03");
    REQUIRE(format_label(1e100, exp2()) == "1.00E+100");

    LabelFormat e0 = exp2();
    e0.decimal_digits = 0;
    REQUIRE(format_label(1998.0, e0) == "1E+03");
}

TEST_CASE("Trim exponent zeros removes leading zeros of the exponent", "[t014][label]") {
    LabelFormat f = exp2();
    f.trim_exponent_zeros = true;
    REQUIRE(format_label(1998.0, f) == "1.99E+3");
    REQUIRE(format_label(0.00213, f) == "2.13E-3");

    LabelFormat one_digit = exp2();
    one_digit.decimal_digits = 1;
    one_digit.trim_exponent_zeros = true;
    REQUIRE(format_label(15000.0, one_digit) == "1.5E+4");
    REQUIRE(format_label(1.5e-7, one_digit) == "1.5E-7");

    // Exponent with two significant digits is untouched by trimming.
    REQUIRE(format_label(1.5e12, f) == "1.50E+12");
    REQUIRE(format_label(1.5e-12, f) == "1.50E-12");
}

// ----------------------------------------------------------------------------
//  Thousands
// ----------------------------------------------------------------------------
TEST_CASE("Thousands groups the integer part only", "[t014][label]") {
    LabelFormat f = fixed2();
    f.thousands = true;
    REQUIRE(format_label(1234567.89, f) == "1,234,567.89");
    REQUIRE(format_label(1234.5, f) == "1,234.50");
    REQUIRE(format_label(999.0, f) == "999.00");
    REQUIRE(format_label(1000.0, f) == "1,000.00");
    REQUIRE(format_label(-1234567.89, f) == "-1,234,567.89");
    REQUIRE(format_label(0.0, f) == "0.00");

    LabelFormat e = exp2();
    REQUIRE(format_label(1234567.0, e) == "1.23E+06");  // thousands never touches exp
}

// ----------------------------------------------------------------------------
//  Absolute value
// ----------------------------------------------------------------------------
TEST_CASE("Absolute value drops the minus sign", "[t014][label]") {
    LabelFormat f = fixed2();
    f.absolute_value = true;
    REQUIRE(format_label(-12.345, f) == "12.35");
    REQUIRE(format_label(12.345, f) == "12.35");

    LabelFormat e = exp2();
    e.absolute_value = true;
    REQUIRE(format_label(-1998.0, e) == "1.99E+03");

    LabelFormat c = compact(3);
    c.absolute_value = true;
    REQUIRE(format_label(-1234.0, c) == "1.23e+03");

    // Absolute value only drops the sign; the hemisphere still follows the sign.
    LabelFormat d = dms(DmsFormat::DDMMSS_E);
    d.absolute_value = true;
    REQUIRE(format_label(-105.2250, d) == "105 13 30 W");

    LabelFormat cand = dms(DmsFormat::DDMMSS_e);
    cand.absolute_value = true;
    REQUIRE(format_label(-105.2250, cand) == "105 13 30 w");
}

// ----------------------------------------------------------------------------
//  Prefix / suffix
// ----------------------------------------------------------------------------
TEST_CASE("Prefix and suffix wrap the formatted label", "[t014][label]") {
    LabelFormat f = fixed2();
    f.prefix = "$";
    REQUIRE(format_label(1234.5, f) == "$1234.50");

    LabelFormat g = fixed2();
    g.thousands = true;
    g.suffix = " ppm";
    REQUIRE(format_label(1234.5, g) == "1,234.50 ppm");

    LabelFormat h = exp2();
    h.prefix = "x=";
    h.suffix = " m";
    REQUIRE(format_label(1998.0, h) == "x=1.99E+03 m");

    // Text overload applies affixes verbatim.
    LabelFormat t;
    t.type = LabelType::Text;
    t.prefix = "Well ";
    t.suffix = " #1";
    REQUIRE(format_label(std::string_view("A-12"), t) == "Well A-12 #1");
}

// ----------------------------------------------------------------------------
//  Compact
// ----------------------------------------------------------------------------
TEST_CASE("Compact chooses the shorter fixed or exponential form", "[t014][label]") {
    // Ch. 29 examples: 3 significant digits -> 1001 = 1e+03,
    //                  1005 = 1.01e+03 (scientific when the integer part
    //                  exceeds the significant-digit budget).
    REQUIRE(format_label(1001.0, compact(3)) == "1e+03");
    REQUIRE(format_label(1005.0, compact(3)) == "1.01e+03");
    REQUIRE(format_label(1998.0, compact(2)) == "2e+03");
    REQUIRE(format_label(1234.0, compact(2)) == "1.2e+03");

    REQUIRE(format_label(123.0, compact(3)) == "123");
    REQUIRE(format_label(1234.0, compact(4)) == "1234");
    REQUIRE(format_label(1234.0, compact(3)) == "1.23e+03");
    REQUIRE(format_label(-1234.0, compact(3)) == "-1.23e+03");
    REQUIRE(format_label(0.0, compact(3)) == "0");
    REQUIRE(format_label(12.5, compact(3)) == "12.5");

    LabelFormat c = compact(3);
    c.trim_exponent_zeros = true;
    REQUIRE(format_label(1001.0, c) == "1e+3");
    REQUIRE(format_label(1005.0, c) == "1.01e+3");

    LabelFormat cth = compact(6);
    cth.thousands = true;
    REQUIRE(format_label(123456.0, cth) == "123,456");
    REQUIRE(format_label(1234.0, cth) == "1,234");
    // Scientific form never carries thousands separators.
    REQUIRE(format_label(123456.0, cth) == "123,456");
    LabelFormat cth3 = compact(3);
    cth3.thousands = true;
    REQUIRE(format_label(123456.0, cth3) == "1.23e+05");
}

// ----------------------------------------------------------------------------
//  DMS — all 9 presets (Ch. 29 sample table uses longitude -105.2250)
// ----------------------------------------------------------------------------
TEST_CASE("DMS sample: ddmmss E and ddmmss e", "[t014][label][dms]") {
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMSS_E)) == "105 13 30 W");
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMSS_e)) == "105 13 30 w");
}

TEST_CASE("DMS sample: ddmmss.ss E and ddmmss.ss e", "[t014][label][dms]") {
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMSSss_E)) == "105 13 30.0 W");
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMSSss_e)) == "105 13 30.0 w");
}

TEST_CASE("DMS sample: ddmm.mm E and ddmm.mm e", "[t014][label][dms]") {
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMmm_E)) == "105 13.5 W");
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDMMmm_e)) == "105 13.5 w");
}

TEST_CASE("DMS sample: d.dd, d.dd E and d.dd e", "[t014][label][dms]") {
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDd)) == "-105.2");
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDd_E)) == "105.2 W");
    REQUIRE(format_label(-105.2250, dms(DmsFormat::DDd_e)) == "105.2 w");
}

TEST_CASE("DMS hemispheres follow the axis and the sign", "[t014][label][dms]") {
    LabelFormat lat = dms(DmsFormat::DDMMSS_E);
    lat.dms_axis = DmsAxis::Latitude;
    REQUIRE(format_label(40.25, lat) == "040 15 00 N");
    REQUIRE(format_label(-40.25, lat) == "040 15 00 S");

    LabelFormat lon = dms(DmsFormat::DDMMSS_E);
    REQUIRE(format_label(105.2250, lon) == "105 13 30 E");
    REQUIRE(format_label(-105.2250, lon) == "105 13 30 W");

    // Positive longitude: d.dd stays unsigned.
    REQUIRE(format_label(105.2250, dms(DmsFormat::DDd)) == "105.2");
}

TEST_CASE("DMS carries 60 seconds/minutes into the next unit", "[t014][label][dms]") {
    LabelFormat f = dms(DmsFormat::DDMMSS_E);
    f.decimal_digits = 0;
    REQUIRE(format_label(-105.2250, f) == "105 13 30 W");
    // 59.999 minutes rounds up and carries into the next degree.
    REQUIRE(format_label(1.9999, dms(DmsFormat::DDMMmm_E)) == "002 00.0 E");
    // Sub-second negative magnitude rounds to zero but keeps its hemisphere.
    LabelFormat whole = dms(DmsFormat::DDMMSS_E);
    whole.decimal_digits = 0;
    REQUIRE(format_label(-0.0001, whole) == "000 00 00 W");
    // 59.9999 seconds rounds up cleanly to the next minute.
    REQUIRE(format_label(10.0 + 59.9999 / 3600.0, whole) == "010 01 00 E");
}

TEST_CASE("DMS use-symbols and embed-space options", "[t014][label][dms]") {
    LabelFormat f = dms(DmsFormat::DDMMSS_E);
    f.decimal_digits = 0;
    f.dms_use_symbols = true;
    REQUIRE(format_label(-105.2250, f) == std::string("105") + kDegree + "13'30\"W");

    f.dms_embed_space = true;
    REQUIRE(format_label(-105.2250, f) ==
            std::string("105") + kDegree + " 13' 30\" W");

    LabelFormat m = dms(DmsFormat::DDMMmm_E);
    m.dms_use_symbols = true;
    m.dms_embed_space = true;
    REQUIRE(format_label(-105.2250, m) == std::string("105") + kDegree + " 13.5' W");

    LabelFormat d = dms(DmsFormat::DDd_E);
    d.dms_use_symbols = true;
    d.dms_embed_space = true;
    REQUIRE(format_label(-105.2250, d) == std::string("105.2") + kDegree + " W");
}

TEST_CASE("DMS suppress leading and trailing zeros", "[t014][label][dms]") {
    LabelFormat f = dms(DmsFormat::DDMMSSss_E);
    f.decimal_digits = 2;
    f.dms_suppress_leading_zeros = true;
    REQUIRE(format_label(5.084, f) == "5 5 2.40 E");

    f.dms_suppress_trailing_zeros = true;
    REQUIRE(format_label(5.084, f) == "5 5 2.4 E");

    LabelFormat whole = dms(DmsFormat::DDMMSS_E);
    whole.decimal_digits = 0;
    whole.dms_suppress_leading_zeros = true;
    REQUIRE(format_label(-105.2250, whole) == "105 13 30 W");
    REQUIRE(format_label(0.5, whole) == "0 30 0 E");

    LabelFormat mm = dms(DmsFormat::DDMMmm_E);
    mm.decimal_digits = 2;
    mm.dms_suppress_trailing_zeros = true;
    REQUIRE(format_label(-105.2250, mm) == "105 13.5 W");
}

TEST_CASE("DMS negative zero and zero value", "[t014][label][dms]") {
    LabelFormat f = dms(DmsFormat::DDMMSS_E);
    REQUIRE(format_label(-0.0, f) == "000 00 00 E");
    REQUIRE(format_label(-0.0, dms(DmsFormat::DDMMSSss_E)) == "000 00 00.0 E");
    REQUIRE(format_label(0.0, dms(DmsFormat::DDd)) == "0.0");
    REQUIRE(format_label(0.0, dms(DmsFormat::DDd_E)) == "0.0 E");
}

// ----------------------------------------------------------------------------
//  Text + non-finite
// ----------------------------------------------------------------------------
TEST_CASE("Text type returns shortest representation", "[t014][label][text]") {
    LabelFormat t;
    t.type = LabelType::Text;
    REQUIRE(format_label(123.5, t) == "123.5");
    REQUIRE(format_label(0.0, t) == "0");
    REQUIRE(format_label(std::string_view("hello"), t) == "hello");
}

TEST_CASE("Non-finite values render bare tokens", "[t014][label][nonfinite]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    LabelFormat f = fixed2();
    f.prefix = "$";
    f.suffix = "!";
    REQUIRE(format_label(nan, f) == "NaN");
    REQUIRE(format_label(inf, f) == "Inf");
    REQUIRE(format_label(-inf, f) == "-Inf");
    f.absolute_value = true;
    REQUIRE(format_label(-inf, f) == "Inf");
}

TEST_CASE("LabelFormat helpers identify hemispheres", "[t014][label][dms]") {
    STATIC_REQUIRE_FALSE(dms_has_hemisphere(DmsFormat::DDd));
    STATIC_REQUIRE(dms_has_hemisphere(DmsFormat::DDd_E));
    STATIC_REQUIRE(dms_lowercase_hemisphere(DmsFormat::DDMMSS_e));
    STATIC_REQUIRE_FALSE(dms_lowercase_hemisphere(DmsFormat::DDMMSS_E));
}

TEST_CASE("DateTime label type delegates to format_datetime with affixes",
          "[t014][label][datetime][f01]") {
    const auto serial = civil_to_serial({2026, 12, 21, 14, 5, 9, 0});
    REQUIRE(serial.has_value());

    LabelFormat f;
    f.type = LabelType::DateTime;
    f.datetime_format = "yyyy-MM-dd HH:mm";
    f.prefix = "[";
    f.suffix = " UTC]";
    REQUIRE(format_label(*serial, f) == "[2026-12-21 14:05 UTC]");

    // Empty datetime_format falls back to ISO default ("yyyy-MM-dd HH:mm:ss").
    LabelFormat def;
    def.type = LabelType::DateTime;
    REQUIRE(format_label(*serial, def) == "2026-12-21 14:05:09");

    // Out-of-range serial date produces "Invalid date".
    REQUIRE(format_label(1e12, def) == "Invalid date");
}
