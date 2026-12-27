// =============================================================================
//  gs_mathtext/label_format.cpp — LabelFormat formatting engine
//  (Task T-014, Spec Ch. 29 "Label Properties").
// =============================================================================

#include "label_format.hpp"
#include "datetime_format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace gs::mathtext {
namespace {

constexpr int kMaxExpBuffer = 512;

// --- Low level number → text via std::to_chars (locale independent) ----------
[[nodiscard]] std::string format_fixed_chars(double x, int precision) {
    std::array<char, kMaxExpBuffer> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), x,
                                   std::chars_format::fixed, precision);
    if (res.ec != std::errc{}) {
        return std::string("0");
    }
    return std::string(buf.data(), res.ptr);
}

[[nodiscard]] std::string format_general_chars(double x) {
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), x);
    if (res.ec != std::errc{}) {
        return std::string("0");
    }
    return std::string(buf.data(), res.ptr);
}

[[nodiscard]] bool has_nonzero_digit(std::string_view s, size_t from = 0) noexcept {
    for (size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if (c >= '1' && c <= '9') return true;
    }
    return false;
}

// Removes a leading '-' when the formatted magnitude is all zeros (e.g. "-0.00").
void normalize_negative_zero(std::string& s) {
    if (!s.empty() && s[0] == '-' && !has_nonzero_digit(s, 1)) {
        s.erase(s.begin());
    }
}

// "1234567.89" -> "1,234,567.89" (groups the integer part only).
[[nodiscard]] std::string group_thousands(const std::string& s) {
    size_t start = 0;
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) start = 1;
    const size_t dot = s.find('.');
    const size_t end = (dot == std::string::npos) ? s.size() : dot;
    if (end <= start || end - start <= 3) return s;

    std::string out = s.substr(0, start);
    size_t lead = (end - start) % 3;
    if (lead == 0) lead = 3;
    out.append(s, start, lead);
    for (size_t i = start + lead; i < end; i += 3) {
        out += ',';
        out.append(s, i, 3);
    }
    if (dot != std::string::npos) out.append(s, dot, std::string::npos);
    return out;
}

// Exponent suffix, e.g. "+03" (or "+3" when trimmed).
[[nodiscard]] std::string make_exponent(int e, char letter, bool trim) {
    std::string out;
    out += letter;
    out += (e < 0) ? '-' : '+';
    const unsigned int mag = static_cast<unsigned int>(e < 0 ? -e : e);
    std::string ds = std::to_string(mag);
    if (!trim && ds.size() < 2) ds.insert(0, 2 - ds.size(), '0');
    out += ds;
    return out;
}

// --- Exact decimal decomposition -------------------------------------------------
// value = digits[0].digits[1..] × 10^exp10, digits has no leading zeros and is
// empty for zero.
struct Decimal {
    bool neg{false};
    std::string digits;
    int exp10{0};

    [[nodiscard]] bool is_zero() const noexcept { return digits.empty(); }
};

[[nodiscard]] Decimal decompose(double x) {
    Decimal d;
    const std::string s = format_general_chars(x);  // shortest round-trip, finite x

    std::string mant = s;
    int exp_part = 0;
    const size_t epos = mant.find_first_of("eE");
    if (epos != std::string::npos) {
        exp_part = std::atoi(mant.c_str() + epos + 1);
        mant.resize(epos);
    }

    std::string int_part;
    std::string frac_part;
    const size_t dot = mant.find('.');
    if (dot == std::string::npos) {
        int_part = mant;
    } else {
        int_part = mant.substr(0, dot);
        frac_part = mant.substr(dot + 1);
    }

    std::string digits = int_part + frac_part;
    const int point_pos = static_cast<int>(int_part.size()) + exp_part;  // digits before the point

    size_t lz = 0;
    while (lz < digits.size() && digits[lz] == '0') ++lz;
    if (lz == digits.size()) {
        return Decimal{};  // zero
    }
    digits.erase(0, lz);
    // Normalize away trailing zeros so digit counts reflect significant digits.
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();

    d.digits = std::move(digits);
    d.exp10 = point_pos - static_cast<int>(lz) - 1;
    return d;
}

// d.ddE±dd scientific formatting. Ch. 29: "if the numeric format is set to
// Exponential with two Decimal digits, then 1998 displays as 1.99E+03" — the
// mantissa is truncated (not rounded) at the requested decimal digits.
[[nodiscard]] std::string format_scientific_chars(double x, int precision, char letter,
                                                  bool trim_exp) {
    if (x == 0.0) {
        std::string mant = "0";
        if (precision > 0) mant += "." + std::string(static_cast<size_t>(precision), '0');
        return mant + make_exponent(0, letter, trim_exp);
    }

    const bool neg = x < 0.0;
    const double mag = neg ? -x : x;
    const Decimal d = decompose(mag);  // shortest round-trip digits
    const size_t want = static_cast<size_t>(precision) + 1;

    std::string digits = d.digits;
    if (digits.size() > want) digits.resize(want);
    else if (digits.size() < want) digits.append(want - digits.size(), '0');

    std::string mant;
    if (neg) mant += '-';
    mant += digits[0];
    if (precision > 0) {
        mant += '.';
        mant.append(digits, 1, std::string::npos);
    }
    return mant + make_exponent(d.exp10, letter, trim_exp);
}

// Rounds `d` to `n` significant digits, half away from zero.
void round_significant(Decimal& d, int n) {
    if (d.is_zero() || static_cast<int>(d.digits.size()) <= n) return;

    const bool round_up = d.digits[static_cast<size_t>(n)] >= '5';
    d.digits.resize(static_cast<size_t>(n));
    if (!round_up) return;

    int i = n - 1;
    while (i >= 0 && d.digits[static_cast<size_t>(i)] == '9') {
        d.digits[static_cast<size_t>(i)] = '0';
        --i;
    }
    if (i < 0) {
        // Carry overflow: 999 -> 1000; keep n digits and bump the exponent.
        d.digits.insert(d.digits.begin(), '1');
        d.digits.resize(static_cast<size_t>(n));
        d.exp10 += 1;
    } else {
        d.digits[static_cast<size_t>(i)] = static_cast<char>(d.digits[static_cast<size_t>(i)] + 1);
    }
    while (d.digits.size() > 1 && d.digits.back() == '0') d.digits.pop_back();
}

[[nodiscard]] std::string render_fixed(const Decimal& d) {
    if (d.is_zero()) return "0";
    const size_t n = d.digits.size();
    std::string out;
    if (d.exp10 >= 0) {
        const size_t int_digits = static_cast<size_t>(d.exp10) + 1;
        if (n >= int_digits) {
            out.append(d.digits, 0, int_digits);
            if (n > int_digits) {
                out += '.';
                out.append(d.digits, int_digits, std::string::npos);
            }
        } else {
            out = d.digits;
            out.append(int_digits - n, '0');
        }
    } else {
        out = "0.";
        out.append(static_cast<size_t>(-d.exp10 - 1), '0');
        out += d.digits;
    }
    return out;
}

[[nodiscard]] std::string render_exponential(const Decimal& d, char letter, bool trim_exp) {
    if (d.is_zero()) return "0";
    // Compact trims trailing zeros of the mantissa as well ("1e+03").
    std::string digits = d.digits;
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    std::string mant;
    mant += digits[0];
    if (digits.size() > 1) {
        mant += '.';
        mant.append(digits, 1, std::string::npos);
    }
    return mant + make_exponent(d.exp10, letter, trim_exp);
}

// --- DMS helpers ---------------------------------------------------------------
[[nodiscard]] uint64_t pow10_u(int d) noexcept {
    uint64_t v = 1;
    for (int i = 0; i < d; ++i) v *= 10;
    return v;
}

[[nodiscard]] std::string pad_uint(uint64_t v, int width, bool suppress_leading) {
    std::string s = std::to_string(v);
    if (!suppress_leading && static_cast<int>(s.size()) < width) {
        s.insert(0, static_cast<size_t>(width) - s.size(), '0');
    }
    return s;
}

// Formats the fractional digits (units of 10^-d) with optional trailing-zero trim.
[[nodiscard]] std::string format_fraction(uint64_t frac, int d, bool suppress_trailing) {
    if (d <= 0) return {};
    std::string s = std::to_string(frac);
    if (static_cast<int>(s.size()) < d) {
        s.insert(0, static_cast<size_t>(d) - s.size(), '0');
    }
    if (suppress_trailing) {
        while (!s.empty() && s.back() == '0') s.pop_back();
    }
    return s;
}

[[nodiscard]] char hemisphere_letter(DmsFormat fmt, DmsAxis axis, bool negative) noexcept {
    char c;
    if (axis == DmsAxis::Latitude) {
        c = negative ? 'S' : 'N';
    } else {
        c = negative ? 'W' : 'E';
    }
    if (dms_lowercase_hemisphere(fmt) && c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

// --- DMS separator helpers ------------------------------------------------------
// Ch. 29: without symbols the D, M, S fields are separated by single spaces.
// With symbols there is no space between a symbol and the next number unless
// "Embed space" is checked.
[[nodiscard]] std::string dms_sep(bool use_symbols, const std::string& symbol, bool embed_space) {
    if (!use_symbols) return std::string(" ");
    return embed_space ? (symbol + " ") : symbol;
}

// Space between the last field/symbol and the hemisphere letter.
[[nodiscard]] std::string dms_hemisphere_gap(bool use_symbols, bool embed_space) {
    if (!use_symbols) return std::string(" ");
    return embed_space ? std::string(" ") : std::string();
}

[[nodiscard]] std::string format_dms(double val, const LabelFormat& f) {
    const DmsFormat fmt = f.dms_format;
    const bool negative = (val < 0.0);
    const double a = std::fabs(val);
    const bool hemisphere = dms_has_hemisphere(fmt);

    const std::string sym_deg = f.dms_use_symbols ? "\xC2\xB0" : "";
    const std::string sym_min = f.dms_use_symbols ? "'" : "";
    const std::string sym_sec = f.dms_use_symbols ? "\"" : "";
    const std::string sp = f.dms_embed_space ? " " : "";
    const bool suppress_lz = f.dms_suppress_leading_zeros;
    const bool suppress_tz = f.dms_suppress_trailing_zeros;
    const int d = std::clamp<int>(f.decimal_digits, 0, 6);

    auto hemisphere_suffix = [&]() -> std::string {
        if (!hemisphere) return {};
        std::string out = dms_hemisphere_gap(f.dms_use_symbols, f.dms_embed_space);
        out += hemisphere_letter(fmt, f.dms_axis, negative);
        return out;
    };

    // --- d.dd presets: plain decimal degrees ----------------------------------
    if (fmt == DmsFormat::DDd || fmt == DmsFormat::DDd_E || fmt == DmsFormat::DDd_e) {
        std::string body;
        if (fmt == DmsFormat::DDd && negative && !f.absolute_value) {
            body += '-';
        }
        std::string deg = format_fixed_chars(a, d);
        normalize_negative_zero(deg);
        if (suppress_tz) {
            const size_t dot = deg.find('.');
            if (dot != std::string::npos) {
                while (!deg.empty() && deg.back() == '0') deg.pop_back();
                if (!deg.empty() && deg.back() == '.') deg.pop_back();
            }
        }
        body += deg;
        if (f.dms_use_symbols) body += sym_deg;
        body += hemisphere_suffix();
        return body;
    }

    // --- degree / minute / second (or decimal-minute) presets -----------------
    // Everything is accumulated in integer units of 10^-d, which makes carries
    // (59.999 -> 60 -> next degree) exact.
    const bool with_seconds = (fmt == DmsFormat::DDMMSS_E || fmt == DmsFormat::DDMMSS_e ||
                               fmt == DmsFormat::DDMMSSss_E || fmt == DmsFormat::DDMMSSss_e);
    const bool include_seconds = with_seconds;
    // ddmmss* formats only print decimal digits in the ".ss" variants; the plain
    // ddmmss variants always print whole seconds.
    const bool seconds_have_fraction =
        (fmt == DmsFormat::DDMMSSss_E || fmt == DmsFormat::DDMMSSss_e);
    const int frac_d = include_seconds ? (seconds_have_fraction ? d : 0) : d;

    const uint64_t scale = pow10_u(frac_d);

    // Guard against absurd magnitudes where the scaled integer would overflow.
    if (a >= 1.0e7) {
        // Fall back to decimal degrees with the degrees symbol only.
        std::string deg = format_fixed_chars(a, d);
        normalize_negative_zero(deg);
        std::string out;
        if (!hemisphere && negative && !f.absolute_value) out += '-';
        out += deg;
        if (f.dms_use_symbols) out += sym_deg;
        out += hemisphere_suffix();
        return out;
    }

    uint64_t units = 0;
    uint64_t deg = 0;
    uint64_t min_int = 0;
    uint64_t frac = 0;

    if (include_seconds) {
        const long double total = static_cast<long double>(a) * 3600.0L *
                                  static_cast<long double>(scale);
        units = static_cast<uint64_t>(std::llroundl(total));
        const uint64_t per_sec = scale;
        const uint64_t per_min = 60 * scale;
        const uint64_t per_deg = 3600 * scale;
        deg = units / per_deg;
        units %= per_deg;
        min_int = units / per_min;
        units %= per_min;
        const uint64_t sec_int = units / per_sec;
        frac = units % per_sec;

        std::string out;
        out += pad_uint(deg, 3, suppress_lz);
        out += dms_sep(f.dms_use_symbols, sym_deg, f.dms_embed_space);
        out += pad_uint(min_int, 2, suppress_lz);
        out += dms_sep(f.dms_use_symbols, sym_min, f.dms_embed_space);
        out += pad_uint(sec_int, 2, suppress_lz);
        const std::string fr = format_fraction(frac, frac_d, suppress_tz);
        if (!fr.empty()) {
            out += '.';
            out += fr;
        }
        // Seconds symbol follows the fractional digits (if any), or the integer.
        out += sym_sec;
        out += hemisphere_suffix();
        return out;
    }

    // ddmm.mm — decimal minutes only
    {
        const long double total = static_cast<long double>(a) * 60.0L *
                                  static_cast<long double>(scale);
        units = static_cast<uint64_t>(std::llroundl(total));
        const uint64_t per_deg = 60 * scale;
        deg = units / per_deg;
        units %= per_deg;
        min_int = units / scale;
        frac = units % scale;

        std::string out;
        out += pad_uint(deg, 3, suppress_lz);
        out += dms_sep(f.dms_use_symbols, sym_deg, f.dms_embed_space);
        out += pad_uint(min_int, 2, suppress_lz);
        const std::string fr = format_fraction(frac, frac_d, suppress_tz);
        if (!fr.empty()) {
            out += '.';
            out += fr;
        }
        out += sym_min;
        out += hemisphere_suffix();
        return out;
    }
}

// --- Type dispatch ---------------------------------------------------------------
[[nodiscard]] std::string format_body(double val, const LabelFormat& f) {
    switch (f.type) {
        case LabelType::Fixed: {
            const double x = f.absolute_value ? std::fabs(val) : val;
            const int prec = std::clamp<int>(f.decimal_digits, 0, 15);
            std::string s = format_fixed_chars(x, prec);
            normalize_negative_zero(s);
            if (f.thousands) s = group_thousands(s);
            return s;
        }
        case LabelType::Exponential: {
            const double x = f.absolute_value ? std::fabs(val) : val;
            const int prec = std::clamp<int>(f.decimal_digits, 0, 15);
            return format_scientific_chars(x, prec, 'E', f.trim_exponent_zeros);
        }
        case LabelType::Compact: {
            const double x = f.absolute_value ? std::fabs(val) : val;
            if (x == 0.0) return "0";
            const bool neg = x < 0.0;
            const double mag = neg ? -x : x;

            // Round half away from zero to `significant_digits` significant
            // digits, then pick the shorter of the fixed and scientific forms.
            Decimal d = decompose(mag);
            const int n = std::clamp<int>(f.significant_digits, 1, 17);
            round_significant(d, n);

            const std::string fixed = render_fixed(d);
            const std::string exp = render_exponential(d, 'e', f.trim_exponent_zeros);

            // Significant digits include those before the decimal point, so a
            // wider integer part forces scientific notation (Ch. 29).
            const bool too_many_integer_digits = (d.exp10 + 1) > n;
            std::string body;
            if (too_many_integer_digits) {
                body = exp;
            } else if (d.exp10 < 0 && exp.size() < fixed.size()) {
                body = exp;
            } else {
                body = fixed;
                if (f.thousands) body = group_thousands(body);
            }
            if (neg) body.insert(body.begin(), '-');
            return body;
        }
        case LabelType::Dms:
            return format_dms(val, f);
        case LabelType::DateTime:
            return format_datetime(val, f.datetime_format);
        case LabelType::Text:
        default:
            return format_general_chars(val);
    }
}

} // namespace

std::string format_label(double val, const LabelFormat& fmt) {
    if (!std::isfinite(val)) {
        std::string body = "NaN";
        if (std::isinf(val)) {
            const bool show_minus = val < 0.0 && !fmt.absolute_value;
            body = show_minus ? "-Inf" : "Inf";
        }
        return body;  // bare token: no prefix/suffix on non-finite markers
    }
    return fmt.prefix + format_body(val, fmt) + fmt.suffix;
}

std::string format_label(std::string_view text, const LabelFormat& fmt) {
    return fmt.prefix + std::string(text) + fmt.suffix;
}

} // namespace gs::mathtext
