// =============================================================================
//  gs_mathtext/datetime_format.cpp — ISO-8601:2004 serial Date/Time engine &
//  Format Builder parser (Task T-015, Spec Ch. 3, 28, 29).
// =============================================================================

#include "datetime_format.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include "gs/core/charconv.hpp"

namespace gs::mathtext {
namespace {

// Howard Hinnant's proleptic Gregorian days-from-civil algorithm (exact for year 0 & negative years).
// Returns days since 1970-01-01.
constexpr int64_t days_from_civil(int64_t y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3u : 9u)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

constexpr void civil_from_days(int64_t z, int32_t& y, uint8_t& m, uint8_t& d) noexcept {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yr = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned day = doy - (153 * mp + 2) / 5 + 1;
    const unsigned mon = mp + (mp < 10 ? 3u : -9u);
    yr += (mon <= 2) ? 1 : 0;
    y = static_cast<int32_t>(yr);
    m = static_cast<uint8_t>(mon);
    d = static_cast<uint8_t>(day);
}

// 1899-12-30 relative to 1970-01-01 is -25569 days.
constexpr int64_t kEpochOffsetDays = 25569;

constexpr bool is_leap(int32_t y) noexcept {
    const int64_t yy = y;
    auto mod = [](int64_t a, int64_t b) { return ((a % b) + b) % b; };
    return (mod(yy, 4) == 0 && mod(yy, 100) != 0) || (mod(yy, 400) == 0);
}

constexpr uint8_t days_in_month(int32_t y, uint8_t m) noexcept {
    constexpr std::array<uint8_t, 12> kDim = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && is_leap(y)) return 29;
    return kDim[m - 1];
}

struct LocaleNames {
    std::array<const char*, 12> months_full;
    std::array<const char*, 12> months_abbr;
    std::array<const char*, 7> days_full;
    std::array<const char*, 7> days_abbr;
};

constexpr LocaleNames kEnUS = {
    {"January","February","March","April","May","June","July","August","September","October","November","December"},
    {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"},
    {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"},
    {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"}
};

constexpr LocaleNames kDeDE = {
    {"Januar","Februar","M\xC3\xA4rz","April","Mai","Juni","Juli","August","September","Oktober","November","Dezember"},
    {"Jan","Feb","Mrz","Apr","Mai","Jun","Jul","Aug","Sep","Okt","Nov","Dez"},
    {"Sonntag","Montag","Dienstag","Mittwoch","Donnerstag","Freitag","Samstag"},
    {"So","Mo","Di","Mi","Do","Fr","Sa"}
};

constexpr LocaleNames kFrFR = {
    {"janvier","f\xC3\xA9vrier","mars","avril","mai","juin","juillet","ao\xC3\xBBt","septembre","octobre","novembre","d\xC3\xA9""cembre"},
    {"janv.","f\xC3\xA9vr.","mars","avr.","mai","juin","juil.","ao\xC3\xBBt","sept.","oct.","nov.","d\xC3\xA9""c."},
    {"dimanche","lundi","mardi","mercredi","jeudi","vendredi","samedi"},
    {"dim.","lun.","mar.","mer.","jeu.","ven.","sam."}
};

const LocaleNames& locale_by_lcid(uint32_t lcid) noexcept {
    switch (lcid & 0xFFFFu) {
        case 0x0407u: return kDeDE;
        case 0x040Cu: return kFrFR;
        default:      return kEnUS;
    }
}

std::string pad_int(int64_t val, int width) {
    const bool neg = val < 0;
    const uint64_t u = neg ? static_cast<uint64_t>(-val) : static_cast<uint64_t>(val);
    std::string s = std::to_string(u);
    while (static_cast<int>(s.size()) < width) s.insert(s.begin(), '0');
    if (neg) s.insert(s.begin(), '-');
    return s;
}

bool parse_int_sv(std::string_view sv, int32_t& out) noexcept {
    if (sv.empty()) return false;
    auto r = gs::core::from_chars(sv.data(), sv.data() + sv.size(), out);
    return r.ec == std::errc{} && r.ptr == sv.data() + sv.size();
}

} // namespace

bool is_valid_serial_date(double serial_days) noexcept {
    return std::isfinite(serial_days) &&
           serial_days >= kMinValidSerialDate &&
           serial_days <= kMaxValidSerialDate;
}

std::optional<double> civil_to_serial(const CivilDateTime& dt) noexcept {
    if (dt.month < 1 || dt.month > 12) return std::nullopt;
    const uint8_t dim = days_in_month(dt.year, dt.month);
    if (dt.day < 1 || dt.day > dim) return std::nullopt;
    if (dt.hour > 23 || dt.minute > 59 || dt.second > 59 || dt.microsecond >= 1'000'000u) {
        return std::nullopt;
    }
    const int64_t serial_day = days_from_civil(dt.year, dt.month, dt.day) + kEpochOffsetDays;
    const double frac = (double(dt.hour) * 3600.0 + double(dt.minute) * 60.0 +
                         double(dt.second) + double(dt.microsecond) * 1e-6) / 86400.0;
    const double s = double(serial_day) + frac;
    if (!is_valid_serial_date(s)) return std::nullopt;
    return s;
}

std::optional<CivilDateTime> serial_to_civil(double serial_days) noexcept {
    if (!is_valid_serial_date(serial_days)) return std::nullopt;
    double whole = std::floor(serial_days);
    double frac = serial_days - whole;
    int64_t usec_total = static_cast<int64_t>(std::llround(frac * 86'400'000'000.0));
    if (usec_total >= 86'400'000'000LL) {
        usec_total -= 86'400'000'000LL;
        whole += 1.0;
    } else if (usec_total < 0) {
        usec_total += 86'400'000'000LL;
        whole -= 1.0;
    }
    CivilDateTime dt;
    civil_from_days(static_cast<int64_t>(whole) - kEpochOffsetDays, dt.year, dt.month, dt.day);
    dt.hour = static_cast<uint8_t>(usec_total / 3'600'000'000LL);
    usec_total %= 3'600'000'000LL;
    dt.minute = static_cast<uint8_t>(usec_total / 60'000'000LL);
    usec_total %= 60'000'000LL;
    dt.second = static_cast<uint8_t>(usec_total / 1'000'000LL);
    dt.microsecond = static_cast<uint32_t>(usec_total % 1'000'000LL);
    return dt;
}

int day_of_week(int32_t year, uint8_t month, uint8_t day) noexcept {
    // 1970-01-01 was Thursday (4)
    const int64_t d = days_from_civil(year, month, day);
    return static_cast<int>(((d + 4) % 7 + 7) % 7);
}

std::optional<double> parse_datetime(std::string_view text) noexcept {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    if (text.empty()) return std::nullopt;

    CivilDateTime dt{};
    // ISO-8601: [±]YYYY-MM-DD([T ]HH:MM(:SS(.fff))?)?
    size_t d1 = text.find('-', text.front() == '-' ? 1 : 0);
    if (d1 != std::string_view::npos) {
        size_t d2 = text.find('-', d1 + 1);
        if (d2 == std::string_view::npos) return std::nullopt;
        size_t sep = text.find_first_of("Tt ", d2 + 1);
        std::string_view date_part = (sep == std::string_view::npos) ? text : text.substr(0, sep);
        int32_t yr = 0, mo = 0, dy = 0;
        if (!parse_int_sv(date_part.substr(0, d1), yr) ||
            !parse_int_sv(date_part.substr(d1 + 1, d2 - d1 - 1), mo) ||
            !parse_int_sv(date_part.substr(d2 + 1), dy)) {
            return std::nullopt;
        }
        if (mo < 1 || mo > 12 || dy < 1 || dy > 31) {
            return std::nullopt;
        }
        dt.year = yr;
        dt.month = static_cast<uint8_t>(mo);
        dt.day = static_cast<uint8_t>(dy);
        if (sep != std::string_view::npos) {
            std::string_view tp = text.substr(sep + 1);
            if (!tp.empty() && (tp.back() == 'Z' || tp.back() == 'z')) tp.remove_suffix(1);
            size_t c1 = tp.find(':');
            if (c1 == std::string_view::npos) return std::nullopt;
            size_t c2 = tp.find(':', c1 + 1);
            int32_t hh = 0, mm = 0, ss = 0;
            if (!parse_int_sv(tp.substr(0, c1), hh)) return std::nullopt;
            if (c2 == std::string_view::npos) {
                if (!parse_int_sv(tp.substr(c1 + 1), mm)) return std::nullopt;
            } else {
                if (!parse_int_sv(tp.substr(c1 + 1, c2 - c1 - 1), mm)) return std::nullopt;
                std::string_view sp = tp.substr(c2 + 1);
                size_t dot = sp.find('.');
                if (dot == std::string_view::npos) {
                    if (!parse_int_sv(sp, ss)) return std::nullopt;
                } else {
                    if (!parse_int_sv(sp.substr(0, dot), ss)) return std::nullopt;
                    std::string_view frac = sp.substr(dot + 1);
                    if (frac.size() > 6) frac = frac.substr(0, 6);
                    for (char fc : frac) {
                        if (fc < '0' || fc > '9') return std::nullopt;
                    }
                    int32_t us = 0;
                    if (!frac.empty() && !parse_int_sv(frac, us)) return std::nullopt;
                    for (size_t k = frac.size(); k < 6; ++k) us *= 10;
                    dt.microsecond = static_cast<uint32_t>(us);
                }
            }
            if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
                return std::nullopt;
            }
            dt.hour = static_cast<uint8_t>(hh);
            dt.minute = static_cast<uint8_t>(mm);
            dt.second = static_cast<uint8_t>(ss);
        }
        return civil_to_serial(dt);
    }

    // M/d/yyyy [hh:mm:ss [AM|PM]]
    size_t s1 = text.find('/');
    if (s1 != std::string_view::npos) {
        size_t s2 = text.find('/', s1 + 1);
        if (s2 == std::string_view::npos) return std::nullopt;
        size_t sp = text.find(' ', s2 + 1);
        std::string_view dp = (sp == std::string_view::npos) ? text : text.substr(0, sp);
        int32_t mo = 0, dy = 0, yr = 0;
        if (!parse_int_sv(dp.substr(0, s1), mo) ||
            !parse_int_sv(dp.substr(s1 + 1, s2 - s1 - 1), dy) ||
            !parse_int_sv(dp.substr(s2 + 1), yr)) {
            return std::nullopt;
        }
        if (mo < 1 || mo > 12 || dy < 1 || dy > 31) {
            return std::nullopt;
        }
        dt.year = yr;
        dt.month = static_cast<uint8_t>(mo);
        dt.day = static_cast<uint8_t>(dy);
        if (sp != std::string_view::npos) {
            std::string_view rest = text.substr(sp + 1);
            while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
            bool has_ampm = false, is_pm = false;
            if (rest.size() >= 2) {
                std::string tail;
                tail.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(rest[rest.size() - 2]))));
                tail.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(rest[rest.size() - 1]))));
                if (tail == "AM" || tail == "PM") {
                    has_ampm = true;
                    is_pm = (tail == "PM");
                    rest.remove_suffix(2);
                    while (!rest.empty() && rest.back() == ' ') rest.remove_suffix(1);
                }
            }
            size_t c1 = rest.find(':');
            if (c1 == std::string_view::npos) return std::nullopt;
            size_t c2 = rest.find(':', c1 + 1);
            int32_t hh = 0, mm = 0, ss = 0;
            if (!parse_int_sv(rest.substr(0, c1), hh)) return std::nullopt;
            if (c2 == std::string_view::npos) {
                if (!parse_int_sv(rest.substr(c1 + 1), mm)) return std::nullopt;
            } else {
                if (!parse_int_sv(rest.substr(c1 + 1, c2 - c1 - 1), mm) ||
                    !parse_int_sv(rest.substr(c2 + 1), ss)) {
                    return std::nullopt;
                }
            }
            if (has_ampm) {
                if (hh < 1 || hh > 12) return std::nullopt;
                if (hh == 12) hh = is_pm ? 12 : 0;
                else if (is_pm) hh += 12;
            }
            if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
                return std::nullopt;
            }
            dt.hour = static_cast<uint8_t>(hh);
            dt.minute = static_cast<uint8_t>(mm);
            dt.second = static_cast<uint8_t>(ss);
        }
        return civil_to_serial(dt);
    }

    return std::nullopt;
}

std::string format_datetime(double serial_days, std::string_view format) {
    auto dt_opt = serial_to_civil(serial_days);
    if (!dt_opt) return "Invalid date";
    const CivilDateTime dt = *dt_opt;

    if (format.empty()) format = "yyyy-MM-dd HH:mm:ss";

    // Detect presence of era tokens (g/G) so years <= 0 display positive historic BC/BCE year
    bool has_era = false;
    for (size_t i = 0; i < format.size(); ++i) {
        if (format[i] == '\\') { ++i; continue; }
        if (format[i] == '\'') { ++i; while (i < format.size() && format[i] != '\'') ++i; continue; }
        if (format[i] == '[') { while (i < format.size() && format[i] != ']') ++i; continue; }
        if (format[i] == 'g' || format[i] == 'G') { has_era = true; break; }
    }

    const int32_t display_year = (has_era && dt.year <= 0) ? (1 - dt.year) : dt.year;
    const bool is_ce = dt.year >= 1;
    const int dow = day_of_week(dt.year, dt.month, dt.day);
    uint32_t lcid = 0x0409u;

    std::string out;
    out.reserve(format.size() + 16);

    for (size_t i = 0; i < format.size(); ) {
        const char ch = format[i];
        if (ch == '\\' && i + 1 < format.size()) {
            out.push_back(format[i + 1]);
            i += 2;
            continue;
        }
        if (ch == '\'') {
            ++i;
            while (i < format.size() && format[i] != '\'') {
                out.push_back(format[i++]);
            }
            if (i < format.size()) ++i;
            continue;
        }
        if (ch == '[') {
            const size_t close = format.find(']', i + 1);
            if (close != std::string_view::npos) {
                std::string_view inner = format.substr(i + 1, close - i - 1);
                if (inner.size() > 2 && inner[0] == '$' && inner[1] == '-') {
                    uint32_t parsed = 0;
                    auto r = gs::core::from_chars(inner.data() + 2, inner.data() + inner.size(), parsed, 16);
                    if (r.ec == std::errc{}) lcid = parsed;
                    i = close + 1;
                    continue;
                }
                if (inner == "h" || inner == "H") {
                    const int64_t total_h = static_cast<int64_t>(std::trunc(serial_days * 24.0 + (serial_days >= 0 ? 1e-9 : -1e-9)));
                    out += std::to_string(total_h);
                    i = close + 1;
                    continue;
                }
                if (inner == "mm" || inner == "m") {
                    const int64_t total_m = static_cast<int64_t>(std::trunc(serial_days * 1440.0 + (serial_days >= 0 ? 1e-9 : -1e-9)));
                    out += (inner.size() == 2) ? pad_int(total_m, 2) : std::to_string(total_m);
                    i = close + 1;
                    continue;
                }
                if (inner == "ss" || inner == "s") {
                    const int64_t total_s = static_cast<int64_t>(std::llround(serial_days * 86400.0));
                    out += (inner.size() == 2) ? pad_int(total_s, 2) : std::to_string(total_s);
                    i = close + 1;
                    continue;
                }
            }
        }

        // Count consecutive identical token chars
        size_t j = i;
        while (j < format.size() && format[j] == ch) ++j;
        const size_t n = j - i;
        const auto& loc = locale_by_lcid(lcid);

        if (ch == 'y') {
            if (n >= 4) out += pad_int(display_year, 4);
            else if (n == 2) out += pad_int(std::abs(display_year) % 100, 2);
            else out += std::to_string(display_year);
            i = j;
        } else if (ch == 'M') {
            if (n >= 5) out.push_back(loc.months_full[dt.month - 1][0]);
            else if (n == 4) out += loc.months_full[dt.month - 1];
            else if (n == 3) out += loc.months_abbr[dt.month - 1];
            else if (n == 2) out += pad_int(dt.month, 2);
            else out += std::to_string(dt.month);
            i = j;
        } else if (ch == 'd') {
            if (n >= 4) out += loc.days_full[static_cast<size_t>(dow)];
            else if (n == 3) out += loc.days_abbr[static_cast<size_t>(dow)];
            else if (n == 2) out += pad_int(dt.day, 2);
            else out += std::to_string(dt.day);
            i = j;
        } else if (ch == 'h') {
            int h12 = dt.hour % 12;
            if (h12 == 0) h12 = 12;
            out += (n >= 2) ? pad_int(h12, 2) : std::to_string(h12);
            i = j;
        } else if (ch == 'H') {
            out += (n >= 2) ? pad_int(dt.hour, 2) : std::to_string(dt.hour);
            i = j;
        } else if (ch == 'm') {
            out += (n >= 2) ? pad_int(dt.minute, 2) : std::to_string(dt.minute);
            i = j;
        } else if (ch == 's') {
            // Handle fractional seconds ss.0..ss.0000
            int frac_digits = 0;
            size_t next_i = j;
            if (j + 1 < format.size() && format[j] == '.' && format[j + 1] == '0') {
                size_t k = j + 1;
                while (k < format.size() && format[k] == '0' && frac_digits < 4) {
                    ++frac_digits;
                    ++k;
                }
                next_i = k;
            }
            out += (n >= 2) ? pad_int(dt.second, 2) : std::to_string(dt.second);
            if (frac_digits > 0) {
                int scale = 1;
                for (int d = 0; d < 6 - frac_digits; ++d) scale *= 10;
                const int frac_val = static_cast<int>(dt.microsecond / static_cast<uint32_t>(scale));
                out.push_back('.');
                out += pad_int(frac_val, frac_digits);
            }
            i = next_i;
        } else if (ch == 't') {
            out += (dt.hour < 12) ? "am" : "pm";
            i = j;
        } else if (ch == 'T') {
            out += (dt.hour < 12) ? "AM" : "PM";
            i = j;
        } else if (ch == 'g') {
            if (n == 2) out += is_ce ? "ad" : "bc";
            else out += is_ce ? "ce" : "bce";
            i = j;
        } else if (ch == 'G') {
            if (n == 2) out += is_ce ? "AD" : "BC";
            else out += is_ce ? "CE" : "BCE";
            i = j;
        } else {
            out.append(format.substr(i, n));
            i = j;
        }
    }
    return out;
}

} // namespace gs::mathtext
