// =============================================================================
//  gs_io/tabular_text.cpp — Tabular ASCII / CSV / DAT / TXT / SLK / DBF &
//  Clipboard (TSV / SYLK / BIFF8) Codec (Task T-029, Spec Ch. 3)
// =============================================================================

#include "tabular_text.hpp"
#include "gs_io_internal.hpp"

#include "../../gs_mathtext/src/datetime_format.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::io {

using gs::core::ErrorCode;
using gs::core::Result;

namespace {

[[nodiscard]] bool is_ascii_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

[[nodiscard]] std::string_view trim_ws(std::string_view s) noexcept {
    while (!s.empty() && is_ascii_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_ascii_space(s.back())) s.remove_suffix(1);
    return s;
}

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

[[nodiscard]] std::string_view strip_bom_view(std::string_view s) noexcept {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return s;
}

[[nodiscard]] bool is_leap_year(int32_t y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

[[nodiscard]] int days_in_month(int32_t y, int m) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && is_leap_year(y)) return 29;
    return kDays[m - 1];
}

[[nodiscard]] bool parse_uint_range(std::string_view s, int& out) noexcept {
    if (s.empty() || s.size() > 6) return false;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

[[nodiscard]] bool parse_time_part(std::string_view s,
                                   uint8_t& hour,
                                   uint8_t& minute,
                                   uint8_t& second,
                                   uint32_t& usec) noexcept {
    s = trim_ws(s);
    if (s.empty()) return true;

    bool has_ampm = false;
    bool is_pm = false;
    if (s.size() >= 2) {
        std::string tail = to_lower_ascii(s.substr(s.size() - 2));
        if (tail == "am" || tail == "pm") {
            has_ampm = true;
            is_pm = (tail == "pm");
            s = trim_ws(s.substr(0, s.size() - 2));
        }
    }

    const std::size_t c1 = s.find(':');
    if (c1 == std::string_view::npos) return false;
    int hh = 0, mm = 0, ss = 0;
    if (!parse_uint_range(s.substr(0, c1), hh)) return false;

    std::string_view rest = s.substr(c1 + 1);
    const std::size_t c2 = rest.find(':');
    if (c2 == std::string_view::npos) {
        if (!parse_uint_range(rest, mm)) return false;
    } else {
        if (!parse_uint_range(rest.substr(0, c2), mm)) return false;
        std::string_view sec_str = rest.substr(c2 + 1);
        const std::size_t dot = sec_str.find('.');
        if (dot == std::string_view::npos) {
            if (!parse_uint_range(sec_str, ss)) return false;
        } else {
            if (!parse_uint_range(sec_str.substr(0, dot), ss)) return false;
            std::string_view frac = sec_str.substr(dot + 1);
            if (frac.empty()) return false;
            uint32_t mult = 100000;
            uint32_t us = 0;
            for (char c : frac) {
                if (c < '0' || c > '9') return false;
                if (mult > 0) {
                    us += static_cast<uint32_t>(c - '0') * mult;
                    mult /= 10;
                }
            }
            usec = us;
        }
    }

    if (has_ampm) {
        if (hh < 1 || hh > 12) return false;
        if (is_pm && hh != 12) hh += 12;
        if (!is_pm && hh == 12) hh = 0;
    }
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) return false;
    hour = static_cast<uint8_t>(hh);
    minute = static_cast<uint8_t>(mm);
    second = static_cast<uint8_t>(ss);
    return true;
}

[[nodiscard]] uint16_t read_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

[[nodiscard]] uint32_t read_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void append_u16_le(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void append_u32_le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

[[nodiscard]] double decode_biff_rk(uint32_t rk) noexcept {
    const bool div100 = (rk & 0x01u) != 0;
    const bool is_int = (rk & 0x02u) != 0;
    double val = 0.0;
    if (is_int) {
        const int32_t signed_rk = static_cast<int32_t>(rk);
        val = static_cast<double>(signed_rk >> 2);
    } else {
        uint64_t bits = static_cast<uint64_t>(rk & 0xFFFFFFFCu) << 32;
        std::memcpy(&val, &bits, sizeof(double));
    }
    if (div100) val /= 100.0;
    return val;
}

[[nodiscard]] std::string format_number_export(double v, char decimal_sep) {
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), (v == 0.0) ? 0.0 : v,
                                   std::chars_format::general, 15);
    if (res.ec != std::errc{}) return "0";
    std::string s(buf, res.ptr);
    if (decimal_sep != '.') {
        for (char& c : s) {
            if (c == '.') c = decimal_sep;
        }
    }
    return s;
}

[[nodiscard]] std::string cell_to_header_string(const TabularCell& c) {
    switch (c.type) {
        case TabularCellType::Blank:    return {};
        case TabularCellType::Text:     return c.text;
        case TabularCellType::Number:   return format_number_export(c.number, '.');
        case TabularCellType::DateTime: return gs::mathtext::format_datetime(c.number, "yyyy-MM-dd");
    }
    return {};
}

}  // namespace

// =============================================================================
//  Locale Number & Date/Time Coercion (6 D/M/Y orders)
// =============================================================================

std::optional<double> parse_locale_datetime(std::string_view text, DateOrder order) noexcept {
    text = trim_ws(text);
    if (text.size() < 6) return std::nullopt;

    // Split optional time portion on first space or 'T'
    std::string_view date_part = text;
    std::string_view time_part;
    const std::size_t sep_pos = text.find_first_of(" Tt");
    if (sep_pos != std::string_view::npos) {
        date_part = text.substr(0, sep_pos);
        time_part = trim_ws(text.substr(sep_pos + 1));
    }

    // Detect date separator: '/', '-', or '.' (must use the same separator twice)
    char sep = 0;
    const std::size_t s1 = date_part.find_first_of("/-.");
    if (s1 == std::string_view::npos) {
        return std::nullopt;
    }
    sep = date_part[s1];
    const std::size_t s2 = date_part.find(sep, s1 + 1);
    if (s2 == std::string_view::npos || date_part.find(sep, s2 + 1) != std::string_view::npos) {
        return std::nullopt;
    }

    int p0 = 0, p1 = 0, p2 = 0;
    const std::string_view tok0 = date_part.substr(0, s1);
    const std::string_view tok1 = date_part.substr(s1 + 1, s2 - (s1 + 1));
    const std::string_view tok2 = date_part.substr(s2 + 1);
    if (!parse_uint_range(tok0, p0) || !parse_uint_range(tok1, p1) || !parse_uint_range(tok2, p2)) {
        return std::nullopt;
    }

    int year = 0, month = 0, day = 0;
    std::size_t year_len = 0;
    switch (order) {
        case DateOrder::MDY: month = p0; day = p1; year = p2; year_len = tok2.size(); break;
        case DateOrder::DMY: day = p0; month = p1; year = p2; year_len = tok2.size(); break;
        case DateOrder::YMD: year = p0; month = p1; day = p2; year_len = tok0.size(); break;
        case DateOrder::YDM: year = p0; day = p1; month = p2; year_len = tok0.size(); break;
        case DateOrder::MYD: month = p0; year = p1; day = p2; year_len = tok1.size(); break;
        case DateOrder::DYM: day = p0; year = p1; month = p2; year_len = tok1.size(); break;
    }

    // Two-digit year pivot (00-49 -> 2000-2049, 50-99 -> 1950-1999)
    if (year_len == 2 && year >= 0 && year <= 99) {
        year += (year < 50) ? 2000 : 1900;
    } else if (year_len != 4) {
        return std::nullopt;
    }

    if (month < 1 || month > 12) return std::nullopt;
    const int max_d = days_in_month(year, month);
    if (day < 1 || day > max_d) return std::nullopt;

    gs::mathtext::CivilDateTime dt;
    dt.year = year;
    dt.month = static_cast<uint8_t>(month);
    dt.day = static_cast<uint8_t>(day);
    if (!parse_time_part(time_part, dt.hour, dt.minute, dt.second, dt.microsecond)) {
        return std::nullopt;
    }
    return gs::mathtext::civil_to_serial(dt);
}

std::optional<double> parse_locale_number(std::string_view text,
                                          char decimal_sep,
                                          char thousands_sep) noexcept {
    text = trim_ws(text);
    if (text.empty()) return std::nullopt;
    if (decimal_sep == thousands_sep && thousands_sep != '\0') return std::nullopt;

    std::size_t i = 0;
    std::string norm;
    norm.reserve(text.size());
    if (text[i] == '+' || text[i] == '-') {
        norm.push_back(text[i++]);
    }
    if (i >= text.size()) return std::nullopt;

    bool has_digits = false;
    bool has_decimal = false;
    int group_digits = 0;
    bool seen_thousands = false;

    while (i < text.size()) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            has_digits = true;
            norm.push_back(c);
            ++group_digits;
            ++i;
        } else if (thousands_sep != '\0' && c == thousands_sep && !has_decimal) {
            // Thousands separator must follow 1..3 digits (or exact 3 after a previous separator)
            if (!has_digits) return std::nullopt;
            if (seen_thousands && group_digits != 3) return std::nullopt;
            if (!seen_thousands && (group_digits < 1 || group_digits > 3)) return std::nullopt;
            seen_thousands = true;
            group_digits = 0;
            ++i;
        } else if (c == decimal_sep && !has_decimal) {
            if (seen_thousands && group_digits != 3) return std::nullopt;
            has_decimal = true;
            norm.push_back('.');
            ++i;
        } else {
            break;
        }
    }

    if (!has_digits) return std::nullopt;
    if (seen_thousands && !has_decimal && group_digits != 3) return std::nullopt;

    if (i < text.size() && (text[i] == 'e' || text[i] == 'E' || text[i] == 'd' || text[i] == 'D')) {
        norm.push_back('e');
        ++i;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
            norm.push_back(text[i++]);
        }
        int exp_digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            norm.push_back(text[i++]);
            ++exp_digits;
        }
        if (exp_digits == 0) return std::nullopt;
    }

    if (i != text.size()) return std::nullopt;

    const char* first = norm.data();
    const char* last = norm.data() + norm.size();
    if (first < last && *first == '+') ++first;  // std::from_chars rejects leading '+'
    double val = 0.0;
    const auto res = gs::core::from_chars(first, last, val);
    if (res.ec != std::errc{} || res.ptr != last || !std::isfinite(val)) return std::nullopt;
    return (val == 0.0) ? 0.0 : val;
}

TabularCell coerce_tabular_cell(std::string_view raw,
                                bool was_quoted,
                                const TabularImportOptions& opts) {
    if (was_quoted) {
        return TabularCell::from_text(std::string(raw));
    }
    if (!raw.empty() && raw.front() == '\'') {
        return TabularCell::from_text(std::string(raw.substr(1)));
    }
    const std::string_view t = trim_ws(raw);
    if (t.empty()) return TabularCell::blank();

    if (auto num = parse_locale_number(t, opts.decimal_separator, opts.thousands_separator);
        num.has_value()) {
        return TabularCell::from_number(*num);
    }

    if (opts.parse_dates) {
        if (auto dt = parse_locale_datetime(t, opts.date_order); dt.has_value()) {
            return TabularCell::from_datetime(*dt);
        }
        if (auto iso = gs::mathtext::parse_datetime(t); iso.has_value()) {
            return TabularCell::from_datetime(*iso);
        }
    }

    return TabularCell::from_text(std::string(t));
}

// =============================================================================
//  Delimited Text Parser & Writer (Multi-delimiter, Qualifiers, Multiline)
// =============================================================================

Result<TabularTable> parse_delimited_text(std::string_view text, const TabularImportOptions& opts) try {
    if (opts.delimiters.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "delimiters cannot be empty");
    }
    if (opts.strip_utf8_bom) {
        text = strip_bom_view(text);
    }

    auto is_delim = [&](char c) noexcept {
        return opts.delimiters.find(c) != std::string::npos;
    };

    TabularTable table;
    table.format = (opts.delimiters == "\t") ? TabularFormat::Tsv : TabularFormat::Csv;

    std::size_t i = 0;
    const std::size_t n = text.size();

    // Skip `opts.skip_rows` physical lines.
    std::size_t skipped = 0;
    while (skipped < opts.skip_rows && i < n) {
        while (i < n && text[i] != '\n' && text[i] != '\r') ++i;
        if (i < n && text[i] == '\r') ++i;
        if (i < n && text[i] == '\n') ++i;
        ++skipped;
    }

    struct RawField {
        std::string text;
        bool quoted{false};
    };

    bool header_consumed = !opts.has_header_row;

    while (i < n) {
        // Check blank line or comment line at start of record
        const std::size_t line_start = i;
        if (text[i] == '\r' || text[i] == '\n') {
            if (text[i] == '\r') ++i;
            if (i < n && text[i] == '\n') ++i;
            if (!opts.skip_blank_lines && header_consumed) {
                table.rows.emplace_back();
            }
            continue;
        }
        if (!opts.comment_prefixes.empty()) {
            std::size_t j = i;
            while (j < n && (text[j] == ' ' || text[j] == '\t')) ++j;
            if (j < n && opts.comment_prefixes.find(text[j]) != std::string::npos) {
                while (i < n && text[i] != '\n' && text[i] != '\r') ++i;
                if (i < n && text[i] == '\r') ++i;
                if (i < n && text[i] == '\n') ++i;
                continue;
            }
        }

        // If collapsing consecutive delimiters, skip leading delimiters on the line (common in DAT)
        if (opts.treat_consecutive_delimiters_as_one) {
            while (i < n && text[i] != '\r' && text[i] != '\n' && is_delim(text[i])) ++i;
            if (i >= n || text[i] == '\r' || text[i] == '\n') {
                if (i < n && text[i] == '\r') ++i;
                if (i < n && text[i] == '\n') ++i;
                continue;
            }
        }

        std::vector<RawField> fields;
        while (i <= n) {
            RawField f;
            // Allow optional spaces before opening qualifier when space is not a delimiter
            const bool space_is_delim = is_delim(' ');
            if (!space_is_delim && opts.text_qualifier != '\0') {
                std::size_t probe = i;
                while (probe < n && text[probe] == ' ') ++probe;
                if (probe < n && text[probe] == opts.text_qualifier) i = probe;
            }

            if (opts.text_qualifier != '\0' && i < n && text[i] == opts.text_qualifier) {
                f.quoted = true;
                ++i;  // skip opening qualifier
                bool closed = false;
                while (i < n) {
                    if (text[i] == opts.text_qualifier) {
                        if (i + 1 < n && text[i + 1] == opts.text_qualifier) {
                            f.text.push_back(opts.text_qualifier);
                            i += 2;
                        } else {
                            ++i;
                            closed = true;
                            break;
                        }
                    } else {
                        f.text.push_back(text[i++]);
                    }
                }
                if (!closed) {
                    return gs::core::make_error(ErrorCode::ParseError,
                                                "unterminated quoted field in tabular text");
                }
                // Consume trailing spaces after closing quote before delimiter/newline
                if (!space_is_delim) {
                    while (i < n && text[i] == ' ') ++i;
                }
            } else {
                while (i < n && text[i] != '\r' && text[i] != '\n' && !is_delim(text[i])) {
                    f.text.push_back(text[i++]);
                }
            }

            fields.push_back(std::move(f));

            if (i < n && is_delim(text[i])) {
                ++i;
                if (opts.treat_consecutive_delimiters_as_one) {
                    while (i < n && text[i] != '\r' && text[i] != '\n' && is_delim(text[i])) ++i;
                    if (i >= n || text[i] == '\r' || text[i] == '\n') {
                        break;  // trailing whitespace delimiter does not produce a phantom blank col
                    }
                }
                continue;
            }
            // End of line or EOF
            if (i < n && text[i] == '\r') ++i;
            if (i < n && text[i] == '\n') ++i;
            break;
        }

        if (opts.skip_blank_lines && fields.size() == 1 && !fields[0].quoted &&
            trim_ws(fields[0].text).empty()) {
            if (i == line_start) break;
            continue;
        }

        if (!header_consumed) {
            table.headers.reserve(fields.size());
            for (const auto& f : fields) {
                table.headers.push_back(f.quoted ? f.text : std::string(trim_ws(f.text)));
            }
            header_consumed = true;
        } else {
            std::vector<TabularCell> row;
            row.reserve(fields.size());
            for (const auto& f : fields) {
                row.push_back(coerce_tabular_cell(f.text, f.quoted, opts));
            }
            table.rows.push_back(std::move(row));
        }
    }

    return table;
} GS_IO_CATCH_ALLOC("parse_delimited_text")

Result<TabularTable> parse_fixed_width_text(std::string_view text, const TabularImportOptions& opts) {
    if (opts.fixed_widths.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "fixed_widths must be non-empty for FixedWidth mode");
    }
    for (std::size_t w : opts.fixed_widths) {
        if (w == 0) {
            return gs::core::make_error(ErrorCode::InvalidArgument, "fixed column width must be > 0");
        }
    }
    if (opts.strip_utf8_bom) {
        text = strip_bom_view(text);
    }

    TabularTable table;
    table.format = TabularFormat::FixedWidth;

    std::size_t pos = 0;
    std::size_t line_idx = 0;
    bool header_consumed = !opts.has_header_row;

    while (pos <= text.size()) {
        if (pos == text.size()) break;
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = (nl < text.size()) ? (nl + 1) : text.size();

        if (line_idx++ < opts.skip_rows) continue;
        if (opts.skip_blank_lines && trim_ws(line).empty()) continue;
        if (!opts.comment_prefixes.empty()) {
            const std::string_view tl = trim_ws(line);
            if (!tl.empty() && opts.comment_prefixes.find(tl.front()) != std::string::npos) continue;
        }

        std::vector<std::string_view> slices;
        slices.reserve(opts.fixed_widths.size());
        std::size_t off = 0;
        for (std::size_t w : opts.fixed_widths) {
            if (off >= line.size()) {
                slices.emplace_back();
            } else {
                const std::size_t take = std::min(w, line.size() - off);
                slices.push_back(line.substr(off, take));
                off += take;
            }
        }

        if (!header_consumed) {
            table.headers.reserve(slices.size());
            for (std::string_view s : slices) {
                table.headers.emplace_back(trim_ws(s));
            }
            header_consumed = true;
        } else {
            std::vector<TabularCell> row;
            row.reserve(slices.size());
            for (std::string_view s : slices) {
                std::string_view ts = trim_ws(s);
                bool quoted = false;
                if (opts.text_qualifier != '\0' && ts.size() >= 2 &&
                    ts.front() == opts.text_qualifier && ts.back() == opts.text_qualifier) {
                    quoted = true;
                    ts = ts.substr(1, ts.size() - 2);
                }
                row.push_back(coerce_tabular_cell(ts, quoted, opts));
            }
            table.rows.push_back(std::move(row));
        }
    }

    return table;
}

Result<std::string> write_delimited_text(const TabularTable& table, const TabularExportOptions& opts) {
    std::string out;
    auto write_field = [&](std::string_view s, bool force_quote) {
        const bool needs_quote =
            opts.text_qualifier != '\0' &&
            (force_quote || s.find(opts.delimiter) != std::string_view::npos ||
             s.find(opts.text_qualifier) != std::string_view::npos ||
             s.find('\n') != std::string_view::npos || s.find('\r') != std::string_view::npos);
        if (!needs_quote) {
            out.append(s);
            return;
        }
        out.push_back(opts.text_qualifier);
        for (char c : s) {
            if (c == opts.text_qualifier) out.push_back(opts.text_qualifier);
            out.push_back(c);
        }
        out.push_back(opts.text_qualifier);
    };

    if (opts.write_headers && !table.headers.empty()) {
        for (std::size_t c = 0; c < table.headers.size(); ++c) {
            if (c > 0) out.push_back(opts.delimiter);
            write_field(table.headers[c], opts.quote_all_text);
        }
        out.push_back('\n');
    }

    for (const auto& row : table.rows) {
        for (std::size_t c = 0; c < row.size(); ++c) {
            if (c > 0) out.push_back(opts.delimiter);
            const TabularCell& cell = row[c];
            switch (cell.type) {
                case TabularCellType::Blank:
                    break;
                case TabularCellType::Number:
                    write_field(format_number_export(cell.number, opts.decimal_separator), false);
                    break;
                case TabularCellType::DateTime:
                    write_field(gs::mathtext::format_datetime(cell.number, opts.datetime_format), false);
                    break;
                case TabularCellType::Text:
                    write_field(cell.text, opts.quote_all_text);
                    break;
            }
        }
        out.push_back('\n');
    }
    return out;
}

// =============================================================================
//  SYLK (.slk) Codec
// =============================================================================

Result<TabularTable> parse_sylk(std::string_view text, const TabularImportOptions& opts) try {
    if (opts.strip_utf8_bom) text = strip_bom_view(text);
    const std::string_view trimmed = trim_ws(text);
    if (trimmed.size() < 3 || trimmed.substr(0, 3) != "ID;") {
        return gs::core::make_error(ErrorCode::ParseError, "SYLK stream must begin with 'ID;'");
    }

    std::map<std::pair<std::size_t, std::size_t>, TabularCell> cells;
    std::size_t cur_row = 1;
    std::size_t cur_col = 1;
    std::size_t max_row = 0;
    std::size_t max_col = 0;

    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = (nl < text.size()) ? (nl + 1) : text.size();

        if (line.empty()) continue;
        if (line == "E") break;
        if (line.size() < 2 || line[0] != 'C' || line[1] != ';') continue;

        // Parse C record fields separated by ';' (note: ";;" inside K"..." is escaped ';')
        std::size_t p = 2;
        bool has_k = false;
        std::string k_val;
        bool k_quoted = false;

        while (p < line.size()) {
            const char code = line[p++];
            if (code == 'Y' || code == 'X') {
                const std::size_t semi = line.find(';', p);
                const std::string_view num_s =
                    (semi == std::string_view::npos) ? line.substr(p) : line.substr(p, semi - p);
                int idx = 0;
                if (parse_uint_range(num_s, idx) && idx >= 1) {
                    if (code == 'Y') cur_row = static_cast<std::size_t>(idx);
                    else cur_col = static_cast<std::size_t>(idx);
                }
                p = (semi == std::string_view::npos) ? line.size() : (semi + 1);
            } else if (code == 'K') {
                has_k = true;
                if (p < line.size() && line[p] == '"') {
                    k_quoted = true;
                    ++p;
                    while (p < line.size()) {
                        if (line[p] == '"') {
                            ++p;
                            if (p < line.size() && line[p] == ';') ++p;
                            break;
                        }
                        if (line[p] == ';' && p + 1 < line.size() && line[p + 1] == ';') {
                            k_val.push_back(';');
                            p += 2;
                        } else {
                            k_val.push_back(line[p++]);
                        }
                    }
                } else {
                    const std::size_t semi = line.find(';', p);
                    k_val = std::string(
                        (semi == std::string_view::npos) ? line.substr(p) : line.substr(p, semi - p));
                    p = (semi == std::string_view::npos) ? line.size() : (semi + 1);
                }
            } else {
                const std::size_t semi = line.find(';', p);
                p = (semi == std::string_view::npos) ? line.size() : (semi + 1);
            }
        }

        if (has_k) {
            const std::size_t r0 = cur_row - 1;
            const std::size_t c0 = cur_col - 1;
            if (cur_row > max_row) max_row = cur_row;
            if (cur_col > max_col) max_col = cur_col;
            if (k_quoted) {
                cells[{r0, c0}] = TabularCell::from_text(std::move(k_val));
            } else {
                cells[{r0, c0}] = coerce_tabular_cell(k_val, false, opts);
            }
        }
    }

    TabularTable table;
    table.format = TabularFormat::Sylk;
    if (max_row == 0 || max_col == 0) return table;

    // Y/X coordinates come from the file (up to INT_MAX each) and the output
    // is dense, so a two-line file could otherwise request ~4.6e18 cells.
    // Cap the dense cell count (overflow-safe) before allocating.
    constexpr std::uint64_t kMaxSylkCells = 1ULL << 26; // 67M cells
    if (static_cast<std::uint64_t>(max_col) > kMaxSylkCells ||
        !detail::plausible_count(static_cast<std::uint64_t>(max_row),
                                 static_cast<std::uint64_t>(max_col), kMaxSylkCells)) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "SYLK table dimensions are implausibly large",
                                    std::to_string(max_row) + " x " + std::to_string(max_col));
    }

    std::size_t start_r = 0;
    if (opts.has_header_row && max_row >= 1) {
        table.headers.resize(max_col);
        for (std::size_t c = 0; c < max_col; ++c) {
            if (auto it = cells.find({0, c}); it != cells.end()) {
                table.headers[c] = cell_to_header_string(it->second);
            }
        }
        start_r = 1;
    }

    table.rows.resize(max_row - start_r, std::vector<TabularCell>(max_col));
    for (const auto& [rc, val] : cells) {
        if (rc.first < start_r) continue;
        table.rows[rc.first - start_r][rc.second] = val;
    }
    return table;
} GS_IO_CATCH_ALLOC("parse_sylk")

Result<std::string> write_sylk(const TabularTable& table) {
    const std::size_t has_hdr = table.headers.empty() ? 0 : 1;
    const std::size_t total_rows = table.rows.size() + has_hdr;
    const std::size_t total_cols = table.col_count();

    auto escape_sylk_str = [](std::string_view s) {
        std::string out;
        out.reserve(s.size() + 2);
        out.push_back('"');
        for (char c : s) {
            if (c == ';') out += ";;";
            else if (c == '"') out.push_back('\'');
            else if (c != '\r' && c != '\n') out.push_back(c);
        }
        out.push_back('"');
        return out;
    };

    std::string out;
    out += "ID;PGriddingStudio\n";
    out += "B;Y" + std::to_string(total_rows) + ";X" + std::to_string(total_cols) + "\n";

    std::size_t y = 1;
    if (has_hdr) {
        for (std::size_t c = 0; c < table.headers.size(); ++c) {
            out += "C;Y" + std::to_string(y) + ";X" + std::to_string(c + 1) + ";K" +
                   escape_sylk_str(table.headers[c]) + "\n";
        }
        ++y;
    }
    for (const auto& row : table.rows) {
        for (std::size_t c = 0; c < row.size(); ++c) {
            const TabularCell& cell = row[c];
            if (cell.is_blank()) continue;
            out += "C;Y" + std::to_string(y) + ";X" + std::to_string(c + 1) + ";K";
            if (cell.is_number() || cell.is_datetime()) {
                out += format_number_export(cell.number, '.');
            } else {
                out += escape_sylk_str(cell.text);
            }
            out.push_back('\n');
        }
        ++y;
    }
    out += "E\n";
    return out;
}

// =============================================================================
//  dBASE III / IV (.dbf) Binary Codec
// =============================================================================

Result<TabularTable> parse_dbf(std::span<const uint8_t> bytes) try {
    if (bytes.size() < 33) {
        return gs::core::make_error(ErrorCode::ParseError, "DBF buffer shorter than 33-byte header");
    }
    const uint32_t num_records = read_u32_le(bytes.data() + 4);
    const uint16_t header_bytes = read_u16_le(bytes.data() + 8);
    const uint16_t record_bytes = read_u16_le(bytes.data() + 10);
    if (header_bytes < 33 || header_bytes > bytes.size() || record_bytes == 0) {
        return gs::core::make_error(ErrorCode::ParseError, "invalid DBF header geometry");
    }

    struct DbfField {
        std::string name;
        char type{'C'};
        uint8_t length{0};
    };
    std::vector<DbfField> fields;
    std::size_t off = 32;
    while (off + 32 <= header_bytes && bytes[off] != 0x0D) {
        DbfField f;
        std::size_t nlen = 0;
        while (nlen < 11 && bytes[off + nlen] != 0) ++nlen;
        f.name.assign(reinterpret_cast<const char*>(bytes.data() + off), nlen);
        f.type = static_cast<char>(bytes[off + 11]);
        f.length = bytes[off + 16];
        fields.push_back(std::move(f));
        off += 32;
    }

    TabularTable table;
    table.format = TabularFormat::Dbf;
    table.headers.reserve(fields.size());
    for (const auto& f : fields) table.headers.push_back(f.name);

    std::size_t rec_pos = header_bytes;
    for (uint32_t r = 0; r < num_records; ++r) {
        if (rec_pos + record_bytes > bytes.size()) break;
        const uint8_t del_flag = bytes[rec_pos];
        if (del_flag == 0x1A) break;
        const std::size_t row_end = rec_pos + record_bytes;
        if (del_flag == '*') {
            rec_pos = row_end;
            continue;  // skip deleted record
        }
        std::size_t fpos = rec_pos + 1;
        std::vector<TabularCell> row;
        row.reserve(fields.size());
        for (const auto& f : fields) {
            if (fpos + f.length > row_end) break;
            std::string_view raw(reinterpret_cast<const char*>(bytes.data() + fpos), f.length);
            fpos += f.length;
            const std::string_view t = trim_ws(raw);
            if (t.empty()) {
                row.push_back(TabularCell::blank());
            } else if (f.type == 'N' || f.type == 'F') {
                if (auto num = parse_locale_number(t, '.', '\0'); num.has_value()) {
                    row.push_back(TabularCell::from_number(*num));
                } else {
                    row.push_back(TabularCell::from_text(std::string(t)));
                }
            } else if (f.type == 'D' && t.size() == 8) {
                int y = 0, m = 0, d = 0;
                if (parse_uint_range(t.substr(0, 4), y) && parse_uint_range(t.substr(4, 2), m) &&
                    parse_uint_range(t.substr(6, 2), d)) {
                    gs::mathtext::CivilDateTime dt{y, static_cast<uint8_t>(m), static_cast<uint8_t>(d)};
                    if (auto ser = gs::mathtext::civil_to_serial(dt); ser.has_value()) {
                        row.push_back(TabularCell::from_datetime(*ser));
                        continue;
                    }
                }
                row.push_back(TabularCell::from_text(std::string(t)));
            } else if (f.type == 'L') {
                const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
                if (c == 'T' || c == 'Y') row.push_back(TabularCell::from_number(1.0));
                else if (c == 'F' || c == 'N') row.push_back(TabularCell::from_number(0.0));
                else row.push_back(TabularCell::blank());
            } else {
                row.push_back(TabularCell::from_text(std::string(t)));
            }
        }
        table.rows.push_back(std::move(row));
        rec_pos = row_end;
    }

    return table;
} GS_IO_CATCH_ALLOC("parse_dbf")

Result<std::vector<uint8_t>> write_dbf(const TabularTable& table) {
    const std::size_t ncols = table.col_count();
    if (ncols == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "cannot write empty DBF with 0 columns");
    }

    struct FieldSpec {
        std::string name;
        char type{'C'};
        uint8_t length{16};
        uint8_t decimals{0};
    };
    std::vector<FieldSpec> specs(ncols);
    for (std::size_t c = 0; c < ncols; ++c) {
        std::string nm = (c < table.headers.size() && !table.headers[c].empty())
                             ? table.headers[c]
                             : ("COL" + std::to_string(c + 1));
        if (nm.size() > 10) nm.resize(10);
        specs[c].name = std::move(nm);

        bool has_num = false, has_dt = false, has_txt = false;
        std::size_t max_txt = 1;
        for (const auto& row : table.rows) {
            if (c >= row.size() || row[c].is_blank()) continue;
            if (row[c].is_number()) has_num = true;
            else if (row[c].is_datetime()) has_dt = true;
            else if (row[c].is_text()) {
                has_txt = true;
                max_txt = std::max(max_txt, row[c].text.size());
            }
        }
        if (has_dt && !has_num && !has_txt) {
            specs[c].type = 'D';
            specs[c].length = 8;
        } else if (has_num && !has_txt && !has_dt) {
            specs[c].type = 'F';
            specs[c].length = 20;
            specs[c].decimals = 6;
        } else {
            specs[c].type = 'C';
            specs[c].length = static_cast<uint8_t>(std::min<std::size_t>(254, std::max<std::size_t>(1, max_txt)));
        }
    }

    const uint16_t header_bytes = static_cast<uint16_t>(32 + ncols * 32 + 1);
    uint16_t record_bytes = 1;
    for (const auto& s : specs) record_bytes = static_cast<uint16_t>(record_bytes + s.length);

    std::vector<uint8_t> out;
    out.reserve(header_bytes + table.rows.size() * record_bytes + 1);

    // 32-byte header
    out.push_back(0x03);  // dBASE III
    out.push_back(126);   // YY (2026 - 1900)
    out.push_back(1);     // MM
    out.push_back(1);     // DD
    append_u32_le(out, static_cast<uint32_t>(table.rows.size()));
    append_u16_le(out, header_bytes);
    append_u16_le(out, record_bytes);
    out.insert(out.end(), 20, 0);

    // Field descriptors (32 bytes each)
    for (const auto& s : specs) {
        std::array<uint8_t, 32> desc{};
        std::memcpy(desc.data(), s.name.data(), std::min<std::size_t>(10, s.name.size()));
        desc[11] = static_cast<uint8_t>(s.type);
        desc[16] = s.length;
        desc[17] = s.decimals;
        out.insert(out.end(), desc.begin(), desc.end());
    }
    out.push_back(0x0D);  // Header terminator

    // Records
    for (const auto& row : table.rows) {
        out.push_back(0x20);  // active (not deleted)
        for (std::size_t c = 0; c < ncols; ++c) {
            const FieldSpec& s = specs[c];
            std::string field(s.length, ' ');
            if (c < row.size() && !row[c].is_blank()) {
                const TabularCell& cell = row[c];
                if (s.type == 'D' && cell.is_datetime()) {
                    if (auto civil = gs::mathtext::serial_to_civil(cell.number); civil.has_value()) {
                        char dbuf[16];
                        std::snprintf(dbuf, sizeof(dbuf), "%04d%02u%02u",
                                      civil->year, civil->month, civil->day);
                        std::memcpy(field.data(), dbuf, 8);
                    }
                } else if (s.type == 'F' && cell.is_number()) {
                    if (std::isfinite(cell.number)) {
                        const double v = (cell.number == 0.0) ? 0.0 : cell.number;
                        std::string ns;
                        char nbuf[128];
                        // Try fixed notation from s.decimals down to 0 so leading
                        // most-significant digits are never truncated.
                        for (int dec = static_cast<int>(s.decimals); dec >= 0; --dec) {
                            const auto res = std::to_chars(nbuf, nbuf + sizeof(nbuf), v,
                                                           std::chars_format::fixed, dec);
                            if (res.ec == std::errc{}) {
                                const std::size_t len = static_cast<std::size_t>(res.ptr - nbuf);
                                if (len <= s.length) {
                                    ns.assign(nbuf, len);
                                    break;
                                }
                            }
                        }
                        // Fallback to general/scientific notation for very wide magnitudes.
                        if (ns.empty()) {
                            for (int prec = 15; prec >= 1; --prec) {
                                const auto res = std::to_chars(nbuf, nbuf + sizeof(nbuf), v,
                                                               std::chars_format::general, prec);
                                if (res.ec == std::errc{}) {
                                    const std::size_t len = static_cast<std::size_t>(res.ptr - nbuf);
                                    if (len <= s.length) {
                                        ns.assign(nbuf, len);
                                        break;
                                    }
                                }
                            }
                        }
                        if (ns.empty()) ns = "0";
                        if (ns.size() <= s.length) {
                            std::memcpy(field.data() + (s.length - ns.size()), ns.data(), ns.size());
                        }
                    }
                } else {
                    std::string ts = cell_to_header_string(cell);
                    std::memcpy(field.data(), ts.data(), std::min<std::size_t>(s.length, ts.size()));
                }
            }
            out.insert(out.end(), field.begin(), field.end());
        }
    }
    out.push_back(0x1A);  // EOF marker
    return out;
}

// =============================================================================
//  OLE2 Compound Binary File (CFBF) Extractor & BIFF5/BIFF8 Codec
// =============================================================================

namespace {

constexpr uint8_t kOle2Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
constexpr uint32_t kOle2EndOfChain = 0xFFFFFFFEu;
constexpr uint32_t kOle2FreeSect   = 0xFFFFFFFFu;
constexpr uint32_t kOle2FirstSpec  = 0xFFFFFFFCu;

[[nodiscard]] bool is_ole2_cfbf(std::span<const uint8_t> bytes) noexcept {
    return bytes.size() >= 8 && std::memcmp(bytes.data(), kOle2Magic, 8) == 0;
}

[[nodiscard]] uint64_t read_u64_le(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(read_u32_le(p)) |
           (static_cast<uint64_t>(read_u32_le(p + 4)) << 32);
}

void append_utf8_cp(std::string& out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

void append_latin1_to_utf8(std::string& out, const uint8_t* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        append_utf8_cp(out, p[i]);
    }
}

void append_utf16le_to_utf8(std::string& out,
                            const uint8_t* p,
                            std::size_t code_units,
                            uint16_t& pending_high) {
    for (std::size_t i = 0; i < code_units; ++i) {
        const uint16_t cu = read_u16_le(p + i * 2);
        if (cu >= 0xD800u && cu <= 0xDBFFu) {
            if (pending_high != 0) append_utf8_cp(out, 0xFFFDu);
            pending_high = cu;
        } else if (cu >= 0xDC00u && cu <= 0xDFFFu) {
            if (pending_high != 0) {
                const uint32_t cp =
                    0x10000u + ((static_cast<uint32_t>(pending_high - 0xD800u) << 10) |
                                static_cast<uint32_t>(cu - 0xDC00u));
                append_utf8_cp(out, cp);
                pending_high = 0;
            } else {
                append_utf8_cp(out, 0xFFFDu);
            }
        } else {
            if (pending_high != 0) {
                append_utf8_cp(out, 0xFFFDu);
                pending_high = 0;
            }
            append_utf8_cp(out, cu);
        }
    }
}

[[nodiscard]] std::string decode_utf16le_string(const uint8_t* p, std::size_t code_units) {
    std::string out;
    out.reserve(code_units);
    uint16_t hi = 0;
    append_utf16le_to_utf8(out, p, code_units, hi);
    if (hi != 0) append_utf8_cp(out, 0xFFFDu);
    return out;
}

[[nodiscard]] std::string biff_error_code_string(uint8_t code) {
    switch (code) {
        case 0x00: return "#NULL!";
        case 0x07: return "#DIV/0!";
        case 0x0F: return "#VALUE!";
        case 0x17: return "#REF!";
        case 0x1D: return "#NAME?";
        case 0x24: return "#NUM!";
        case 0x2A: return "#N/A";
        default:   return "#ERR";
    }
}

[[nodiscard]] bool biff_is_builtin_date_fmt(uint16_t fmt_id) noexcept {
    switch (fmt_id) {
        case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22:
        case 27: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36:
        case 45: case 46: case 47:
        case 50: case 51: case 52: case 53: case 54: case 55: case 56: case 57: case 58:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool biff_format_code_is_date(std::string_view code) noexcept {
    bool in_quotes = false;
    bool in_bracket = false;
    bool escaped = false;
    for (char c : code) {
        if (escaped) { escaped = false; continue; }
        if (c == '\\' || c == '_' || c == '*') { escaped = true; continue; }
        if (c == '"') { in_quotes = !in_quotes; continue; }
        if (in_quotes) continue;
        if (c == '[') { in_bracket = true; continue; }
        if (c == ']') { in_bracket = false; continue; }
        if (in_bracket) continue;
        const char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (lc == 'y' || lc == 'm' || lc == 'd' || lc == 'h' || lc == 's') return true;
    }
    return false;
}

struct BiffSegment {
    const uint8_t* data{nullptr};
    std::size_t size{0};
};

struct BiffSegCursor {
    std::vector<BiffSegment> segs;
    std::size_t seg_idx{0};
    std::size_t off{0};

    [[nodiscard]] bool eof() const noexcept {
        return seg_idx >= segs.size() ||
               (seg_idx + 1 == segs.size() && off >= segs[seg_idx].size);
    }

    bool advance_empty() noexcept {
        while (seg_idx < segs.size() && off >= segs[seg_idx].size) {
            ++seg_idx;
            off = 0;
        }
        return seg_idx < segs.size();
    }

    bool read_raw(uint8_t* dst, std::size_t n) noexcept {
        std::size_t got = 0;
        while (got < n) {
            if (!advance_empty()) return false;
            const std::size_t avail = segs[seg_idx].size - off;
            const std::size_t take = std::min(n - got, avail);
            std::memcpy(dst + got, segs[seg_idx].data + off, take);
            off += take;
            got += take;
        }
        return true;
    }

    bool read_u8(uint8_t& out) noexcept { return read_raw(&out, 1); }

    bool read_u16(uint16_t& out) noexcept {
        uint8_t b[2]{};
        if (!read_raw(b, 2)) return false;
        out = read_u16_le(b);
        return true;
    }

    bool read_u32(uint32_t& out) noexcept {
        uint8_t b[4]{};
        if (!read_raw(b, 4)) return false;
        out = read_u32_le(b);
        return true;
    }

    bool skip_raw(std::size_t n) noexcept {
        std::size_t rem = n;
        while (rem > 0) {
            if (!advance_empty()) return false;
            const std::size_t avail = segs[seg_idx].size - off;
            const std::size_t take = std::min(rem, avail);
            off += take;
            rem -= take;
        }
        return true;
    }

    // Reads a BIFF8 XLUnicodeRichExtendedString starting with [cch:2][flags:1]
    // across CONTINUE (0x003C) boundaries (where each mid-string CONTINUE starts
    // with a 1-byte grbit option flag).
    bool read_biff8_rich_string(std::string& out) {
        uint16_t cch = 0;
        uint8_t flags = 0;
        if (!read_u16(cch) || !read_u8(flags)) return false;
        bool high_byte = (flags & 0x01u) != 0;
        const bool has_ext = (flags & 0x04u) != 0;
        const bool has_rt  = (flags & 0x08u) != 0;

        uint16_t rt_runs = 0;
        if (has_rt && !read_u16(rt_runs)) return false;
        uint32_t ext_len = 0;
        if (has_ext && !read_u32(ext_len)) return false;

        out.clear();
        out.reserve(cch);
        std::size_t chars_left = cch;
        uint16_t pending_hi = 0;

        while (chars_left > 0) {
            if (seg_idx >= segs.size()) return false;
            if (off >= segs[seg_idx].size) {
                ++seg_idx;
                off = 0;
                if (seg_idx >= segs.size()) return false;
                // Crossing into a CONTINUE record mid-string: first byte is option flags.
                if (segs[seg_idx].size == 0) continue;
                const uint8_t cont_flags = segs[seg_idx].data[off++];
                high_byte = (cont_flags & 0x01u) != 0;
                continue;
            }
            const std::size_t avail = segs[seg_idx].size - off;
            if (high_byte) {
                const std::size_t units = std::min(chars_left, avail / 2);
                if (units == 0) {
                    // Odd trailing byte at boundary; advance to next CONTINUE.
                    off = segs[seg_idx].size;
                    continue;
                }
                append_utf16le_to_utf8(out, segs[seg_idx].data + off, units, pending_hi);
                off += units * 2;
                chars_left -= units;
            } else {
                const std::size_t units = std::min(chars_left, avail);
                append_latin1_to_utf8(out, segs[seg_idx].data + off, units);
                off += units;
                chars_left -= units;
            }
        }
        if (pending_hi != 0) append_utf8_cp(out, 0xFFFDu);

        if (rt_runs > 0) {
            if (!skip_raw(static_cast<std::size_t>(rt_runs) * 4u)) return false;
        }
        if (ext_len > 0) {
            if (!skip_raw(static_cast<std::size_t>(ext_len))) return false;
        }
        return true;
    }
};

std::vector<BiffSegment> gather_with_continues(std::span<const uint8_t> bytes,
                                               const uint8_t* first_p,
                                               uint16_t first_len,
                                               std::size_t& pos) {
    std::vector<BiffSegment> segs;
    segs.push_back(BiffSegment{first_p, first_len});
    while (pos + 4 <= bytes.size()) {
        const uint16_t next_op = read_u16_le(bytes.data() + pos);
        if (next_op != 0x003Cu) break;  // CONTINUE
        const uint16_t clen = read_u16_le(bytes.data() + pos + 2);
        if (pos + 4 + clen > bytes.size()) break;
        segs.push_back(BiffSegment{bytes.data() + pos + 4, clen});
        pos += 4 + clen;
    }
    return segs;
}

struct BiffGlobals {
    std::vector<std::string> sst;
    std::vector<BiffSheetInfo> sheets;
    std::vector<uint16_t> xf_fmt_ids;
    std::map<uint16_t, std::string> custom_fmts;
    bool date1904{false};

    [[nodiscard]] bool xf_is_date(uint16_t xf) const noexcept {
        if (xf >= xf_fmt_ids.size()) return false;
        const uint16_t fid = xf_fmt_ids[xf];
        if (biff_is_builtin_date_fmt(fid)) return true;
        if (auto it = custom_fmts.find(fid); it != custom_fmts.end()) {
            return biff_format_code_is_date(it->second);
        }
        return false;
    }
};

void parse_biff_globals_substream(std::span<const uint8_t> bytes,
                                  std::size_t& pos,
                                  BiffGlobals& g) {
    while (pos + 4 <= bytes.size()) {
        const uint16_t op = read_u16_le(bytes.data() + pos);
        const uint16_t len = read_u16_le(bytes.data() + pos + 2);
        pos += 4;
        if (pos + len > bytes.size()) break;
        const uint8_t* p = bytes.data() + pos;
        pos += len;

        if (op == 0x000Au) break;  // EOF of globals substream

        if (op == 0x0022u && len >= 2) {
            // DATEMODE: 1 = 1904 date system
            g.date1904 = (read_u16_le(p) == 1);
        } else if (op == 0x0085u && len >= 7) {
            // BOUNDSHEET: bof_off(4), grbit(2), cch(1), [flags(1),] name
            BiffSheetInfo info;
            info.bof_offset = read_u32_le(p);
            const uint16_t grbit = read_u16_le(p + 4);
            info.hidden = ((grbit & 0x0003u) != 0);
            const uint8_t cch = p[6];
            if (len == 7u + cch) {
                // BIFF5 8-bit name
                append_latin1_to_utf8(info.name, p + 7, cch);
            } else if (len >= 8u) {
                // BIFF8 ShortXLUnicodeString
                const bool high_byte = (p[7] & 0x01u) != 0;
                if (high_byte && 8u + static_cast<std::size_t>(cch) * 2u <= len) {
                    info.name = decode_utf16le_string(p + 8, cch);
                } else if (!high_byte && 8u + static_cast<std::size_t>(cch) <= len) {
                    append_latin1_to_utf8(info.name, p + 8, cch);
                }
            }
            info.index = static_cast<uint32_t>(g.sheets.size());
            g.sheets.push_back(std::move(info));
        } else if (op == 0x041Eu && len >= 5) {
            // FORMAT (BIFF8): fmt_id(2), cch(2), flags(1), chars
            const uint16_t fid = read_u16_le(p);
            const uint16_t cch = read_u16_le(p + 2);
            const bool high_byte = (p[4] & 0x01u) != 0;
            std::string fstr;
            if (high_byte && 5u + static_cast<std::size_t>(cch) * 2u <= len) {
                fstr = decode_utf16le_string(p + 5, cch);
            } else if (!high_byte && 5u + static_cast<std::size_t>(cch) <= len) {
                append_latin1_to_utf8(fstr, p + 5, cch);
            }
            if (!fstr.empty()) g.custom_fmts[fid] = std::move(fstr);
        } else if (op == 0x00E0u && len >= 4) {
            // XF: font_idx(2), fmt_id(2), ...
            g.xf_fmt_ids.push_back(read_u16_le(p + 2));
        } else if (op == 0x00FCu && len >= 8) {
            // SST + any following CONTINUE (0x003C) records
            auto segs = gather_with_continues(bytes, p, len, pos);
            BiffSegCursor cur{std::move(segs), 0, 0};
            uint32_t total_cnt = 0;
            uint32_t unique_cnt = 0;
            if (cur.read_u32(total_cnt) && cur.read_u32(unique_cnt)) {
                (void)total_cnt;
                g.sst.reserve(std::min<std::size_t>(unique_cnt, 1'000'000u));
                for (uint32_t u = 0; u < unique_cnt; ++u) {
                    std::string s;
                    if (!cur.read_biff8_rich_string(s)) break;
                    g.sst.push_back(std::move(s));
                }
            }
        }
    }
}

}  // namespace

Result<std::vector<uint8_t>> extract_ole2_workbook_stream(std::span<const uint8_t> bytes) {
    if (!is_ole2_cfbf(bytes) || bytes.size() < 512) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "not a valid OLE2 Compound Binary File");
    }

    const uint16_t major_ver = read_u16_le(bytes.data() + 28);
    const uint16_t sector_shift = read_u16_le(bytes.data() + 30);
    const uint16_t mini_shift = read_u16_le(bytes.data() + 32);
    if ((sector_shift != 9 && sector_shift != 12) || mini_shift < 3 || mini_shift > sector_shift) {
        return gs::core::make_error(ErrorCode::ParseError, "unsupported OLE2 sector geometry");
    }
    const std::size_t sector_size = std::size_t{1} << sector_shift;
    const std::size_t mini_sector_size = std::size_t{1} << mini_shift;
    if (bytes.size() < sector_size) {
        return gs::core::make_error(ErrorCode::ParseError, "truncated OLE2 header");
    }

    const uint32_t first_dir_sec     = read_u32_le(bytes.data() + 48);
    const uint32_t mini_cutoff       = read_u32_le(bytes.data() + 56);
    const uint32_t first_minifat_sec = read_u32_le(bytes.data() + 60);
    const uint32_t num_minifat_sec   = read_u32_le(bytes.data() + 64);
    const uint32_t first_difat_sec   = read_u32_le(bytes.data() + 68);
    const uint32_t num_difat_sec     = read_u32_le(bytes.data() + 72);

    auto sector_offset = [&](uint32_t sec) noexcept -> uint64_t {
        return (static_cast<uint64_t>(sec) + 1u) * static_cast<uint64_t>(sector_size);
    };

    // 1. Collect FAT sector indices from header DIFAT (109 entries) + DIFAT chain.
    std::vector<uint32_t> fat_secs;
    for (std::size_t i = 0; i < 109; ++i) {
        const uint32_t s = read_u32_le(bytes.data() + 76 + i * 4);
        if (s < kOle2FirstSpec) fat_secs.push_back(s);
    }
    uint32_t difat_sec = first_difat_sec;
    const std::size_t entries_per_sec = sector_size / 4;
    for (uint32_t step = 0; step < num_difat_sec && difat_sec < kOle2FirstSpec; ++step) {
        const uint64_t off = sector_offset(difat_sec);
        if (off + sector_size > bytes.size()) break;
        for (std::size_t k = 0; k + 1 < entries_per_sec; ++k) {
            const uint32_t s = read_u32_le(bytes.data() + off + k * 4);
            if (s < kOle2FirstSpec) fat_secs.push_back(s);
        }
        difat_sec = read_u32_le(bytes.data() + off + (entries_per_sec - 1) * 4);
    }

    // 2. Build the flat FAT table.
    std::vector<uint32_t> fat;
    fat.reserve(fat_secs.size() * entries_per_sec);
    for (uint32_t fs : fat_secs) {
        const uint64_t off = sector_offset(fs);
        if (off + sector_size > bytes.size()) continue;
        for (std::size_t k = 0; k < entries_per_sec; ++k) {
            fat.push_back(read_u32_le(bytes.data() + off + k * 4));
        }
    }
    if (fat.empty()) {
        return gs::core::make_error(ErrorCode::ParseError, "OLE2 file has empty FAT");
    }

    auto read_fat_chain = [&](uint32_t start_sec, uint64_t max_bytes) -> std::vector<uint8_t> {
        std::vector<uint8_t> out;
        if (max_bytes != UINT64_MAX && max_bytes <= bytes.size()) {
            out.reserve(static_cast<std::size_t>(max_bytes));
        }
        uint32_t sec = start_sec;
        std::size_t steps = 0;
        const std::size_t max_steps = fat.size() + 1;
        while (sec < kOle2FirstSpec && sec < fat.size() && steps < max_steps) {
            const uint64_t off = sector_offset(sec);
            if (off >= bytes.size()) break;
            const std::size_t take = static_cast<std::size_t>(
                std::min<uint64_t>(sector_size, bytes.size() - off));
            out.insert(out.end(), bytes.data() + off, bytes.data() + off + take);
            if (max_bytes != UINT64_MAX && out.size() >= max_bytes) {
                out.resize(static_cast<std::size_t>(max_bytes));
                break;
            }
            const uint32_t next = fat[sec];
            if (next == kOle2EndOfChain || next == kOle2FreeSect) break;
            sec = next;
            ++steps;
        }
        return out;
    };

    // 3. Read directory stream (128-byte entries).
    const std::vector<uint8_t> dir_bytes = read_fat_chain(first_dir_sec, bytes.size());
    if (dir_bytes.size() < 128) {
        return gs::core::make_error(ErrorCode::ParseError, "OLE2 directory stream is empty");
    }

    uint32_t root_start_sec = kOle2EndOfChain;
    uint64_t root_size = 0;
    bool found_wb = false;
    uint32_t wb_start_sec = kOle2EndOfChain;
    uint64_t wb_size = 0;

    for (std::size_t off = 0; off + 128 <= dir_bytes.size(); off += 128) {
        const uint8_t* ent = dir_bytes.data() + off;
        const uint8_t obj_type = ent[66];
        const uint16_t name_bytes = std::min<uint16_t>(read_u16_le(ent + 64), 64);
        const uint32_t ssec = read_u32_le(ent + 116);
        const uint64_t ssize = (major_ver >= 4)
                                   ? read_u64_le(ent + 120)
                                   : static_cast<uint64_t>(read_u32_le(ent + 120));
        if (obj_type == 5) {
            root_start_sec = ssec;
            root_size = ssize;
            continue;
        }
        if (obj_type != 2 || name_bytes < 2) continue;
        std::size_t units = name_bytes / 2;
        if (units > 0 && read_u16_le(ent + (units - 1) * 2) == 0) --units;
        const std::string ename = to_lower_ascii(decode_utf16le_string(ent, units));
        if (ename == "workbook" || ename == "book") {
            found_wb = true;
            wb_start_sec = ssec;
            wb_size = ssize;
            if (ename == "workbook") break;
        }
    }

    if (!found_wb) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "OLE2 container does not contain a Workbook/Book stream");
    }
    if (wb_size == 0) {
        return gs::core::make_error(ErrorCode::ParseError, "OLE2 Workbook stream is empty");
    }

    // 4. Extract Workbook stream via MiniFAT (when < mini_cutoff) or regular FAT.
    if (wb_size < mini_cutoff && root_start_sec < kOle2FirstSpec &&
        first_minifat_sec < kOle2FirstSpec) {
        const std::vector<uint8_t> mini_stream = read_fat_chain(root_start_sec, root_size);
        const std::vector<uint8_t> minifat_raw =
            read_fat_chain(first_minifat_sec,
                           static_cast<uint64_t>(std::max<uint32_t>(1, num_minifat_sec)) * sector_size);
        std::vector<uint32_t> minifat;
        minifat.reserve(minifat_raw.size() / 4);
        for (std::size_t i = 0; i + 4 <= minifat_raw.size(); i += 4) {
            minifat.push_back(read_u32_le(minifat_raw.data() + i));
        }
        std::vector<uint8_t> out;
        out.reserve(static_cast<std::size_t>(wb_size));
        uint32_t msec = wb_start_sec;
        std::size_t steps = 0;
        const std::size_t max_steps = minifat.size() + 1;
        while (msec < kOle2FirstSpec && msec < minifat.size() && steps < max_steps &&
               out.size() < wb_size) {
            const uint64_t moff = static_cast<uint64_t>(msec) * mini_sector_size;
            if (moff >= mini_stream.size()) break;
            const std::size_t take = static_cast<std::size_t>(
                std::min<uint64_t>(mini_sector_size, mini_stream.size() - moff));
            out.insert(out.end(), mini_stream.data() + moff, mini_stream.data() + moff + take);
            const uint32_t next = minifat[msec];
            if (next == kOle2EndOfChain || next == kOle2FreeSect) break;
            msec = next;
            ++steps;
        }
        if (out.size() > wb_size) out.resize(static_cast<std::size_t>(wb_size));
        if (out.empty()) {
            return gs::core::make_error(ErrorCode::ParseError,
                                        "failed reading MiniFAT Workbook stream");
        }
        return out;
    }

    auto out = read_fat_chain(wb_start_sec, wb_size);
    if (out.empty()) {
        return gs::core::make_error(ErrorCode::ParseError, "failed reading FAT Workbook stream");
    }
    return out;
}

Result<std::vector<BiffSheetInfo>> biff_list_sheets(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> extracted;
    if (is_ole2_cfbf(bytes)) {
        auto wb = extract_ole2_workbook_stream(bytes);
        if (!wb) return wb.error();
        extracted = std::move(*wb);
        bytes = extracted;
    }
    if (bytes.size() < 4) {
        return gs::core::make_error(ErrorCode::ParseError, "BIFF stream too short");
    }
    const uint16_t first_op = read_u16_le(bytes.data());
    const uint16_t first_len = read_u16_le(bytes.data() + 2);
    if (first_op != 0x0809 && first_op != 0x0409 && first_op != 0x0209 && first_op != 0x0009) {
        return gs::core::make_error(ErrorCode::ParseError, "BIFF stream missing BOF record");
    }
    if (4u + first_len > bytes.size()) {
        return gs::core::make_error(ErrorCode::ParseError, "truncated BIFF BOF record");
    }
    const uint16_t bof_type = (first_len >= 4) ? read_u16_le(bytes.data() + 6) : 0x0010u;
    if (bof_type == 0x0005u) {
        std::size_t pos = 4u + first_len;
        BiffGlobals globals;
        parse_biff_globals_substream(bytes, pos, globals);
        if (!globals.sheets.empty()) return globals.sheets;
    }
    return std::vector<BiffSheetInfo>{BiffSheetInfo{"Sheet1", 0, 0, false}};
}

Result<TabularTable> parse_biff_sheet(std::span<const uint8_t> bytes,
                                      std::optional<uint32_t> sheet_index,
                                      bool detect_dates) {
    std::vector<uint8_t> extracted;
    if (is_ole2_cfbf(bytes)) {
        auto wb = extract_ole2_workbook_stream(bytes);
        if (!wb) return wb.error();
        extracted = std::move(*wb);
        bytes = extracted;
    }

    if (bytes.size() < 4) {
        return gs::core::make_error(ErrorCode::ParseError, "BIFF stream too short");
    }
    const uint16_t first_op = read_u16_le(bytes.data());
    const uint16_t first_len = read_u16_le(bytes.data() + 2);
    if (first_op != 0x0809 && first_op != 0x0409 && first_op != 0x0209 && first_op != 0x0009) {
        return gs::core::make_error(ErrorCode::ParseError, "BIFF stream missing BOF record");
    }
    if (4u + first_len > bytes.size()) {
        return gs::core::make_error(ErrorCode::ParseError, "truncated BIFF BOF record");
    }

    BiffGlobals globals;
    std::size_t pos = 0;
    const uint16_t first_bof_type = (first_len >= 4) ? read_u16_le(bytes.data() + 6) : 0x0010u;

    if (first_bof_type == 0x0005u) {
        // Workbook Globals substream: collect SST, BOUNDSHEET, FORMAT, XF, DATEMODE.
        pos = 4u + first_len;
        parse_biff_globals_substream(bytes, pos, globals);
        if (!globals.sheets.empty()) {
            const uint32_t idx = sheet_index.value_or(0u);
            if (idx >= globals.sheets.size()) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                            "BIFF worksheet index out of range");
            }
            const uint32_t bof_off = globals.sheets[idx].bof_offset;
            if (bof_off + 4 <= bytes.size()) {
                pos = bof_off;
            }
        }
    } else if (sheet_index.has_value() && *sheet_index > 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "BIFF worksheet index out of range");
    }

    std::map<std::pair<std::size_t, std::size_t>, TabularCell> cells;
    std::size_t max_r = 0, max_c = 0;
    auto put_cell = [&](std::size_t r, std::size_t c, TabularCell val) {
        cells[{r, c}] = std::move(val);
        if (r + 1 > max_r) max_r = r + 1;
        if (c + 1 > max_c) max_c = c + 1;
    };
    auto make_num_or_date = [&](double v, uint16_t xf) -> TabularCell {
        if (detect_dates && globals.xf_is_date(xf)) {
            if (globals.date1904) v += 1462.0;
            return TabularCell::from_datetime(v);
        }
        return TabularCell::from_number(v);
    };

    std::optional<std::pair<std::size_t, std::size_t>> pending_formula_rc;

    while (pos + 4 <= bytes.size()) {
        const uint16_t op = read_u16_le(bytes.data() + pos);
        const uint16_t len = read_u16_le(bytes.data() + pos + 2);
        pos += 4;
        if (pos + len > bytes.size()) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated BIFF record payload");
        }
        const uint8_t* p = bytes.data() + pos;
        pos += len;

        if (op == 0x000Au) break;  // EOF

        if (op != 0x0207u && op != 0x04BCu && op != 0x0221u && op != 0x003Cu) {
            pending_formula_rc.reset();
        }

        if (op == 0x0203u && len >= 14) {
            // NUMBER: row(2), col(2), xf(2), ieee754(8)
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint16_t xf = read_u16_le(p + 4);
            double v = 0.0;
            std::memcpy(&v, p + 6, sizeof(double));
            put_cell(r, c, make_num_or_date(v, xf));
        } else if (op == 0x027Eu && len >= 10) {
            // RK: row(2), col(2), xf(2), rk(4)
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint16_t xf = read_u16_le(p + 4);
            put_cell(r, c, make_num_or_date(decode_biff_rk(read_u32_le(p + 6)), xf));
        } else if (op == 0x00BDu && len >= 6) {
            // MULRK: row(2), colFirst(2), [xf(2), rk(4)]..., colLast(2)
            const uint16_t r = read_u16_le(p);
            const uint16_t c0 = read_u16_le(p + 2);
            const std::size_t count = static_cast<std::size_t>(len - 6) / 6;
            for (std::size_t k = 0; k < count; ++k) {
                const uint16_t xf = read_u16_le(p + 4 + k * 6);
                const uint32_t rk = read_u32_le(p + 4 + k * 6 + 2);
                put_cell(r, c0 + k, make_num_or_date(decode_biff_rk(rk), xf));
            }
        } else if ((op == 0x0204u || op == 0x00D6u) && len >= 8) {
            // LABEL / RSTRING: row(2), col(2), xf(2), slen(2), [flags/chars]
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint16_t slen = read_u16_le(p + 6);
            if (len == 8u + slen) {
                std::string s;
                append_latin1_to_utf8(s, p + 8, slen);
                put_cell(r, c, TabularCell::from_text(std::move(s)));
            } else if (len >= 9u) {
                auto segs = gather_with_continues(bytes, p + 6, static_cast<uint16_t>(len - 6), pos);
                BiffSegCursor cur{std::move(segs), 0, 0};
                std::string s;
                if (cur.read_biff8_rich_string(s)) {
                    put_cell(r, c, TabularCell::from_text(std::move(s)));
                }
            }
        } else if (op == 0x00FCu && len >= 8) {
            // Inline SST inside a standalone BIFF stream (supports CONTINUE + UTF-16LE + runs)
            auto segs = gather_with_continues(bytes, p, len, pos);
            BiffSegCursor cur{std::move(segs), 0, 0};
            uint32_t total_cnt = 0;
            uint32_t unique_cnt = 0;
            if (cur.read_u32(total_cnt) && cur.read_u32(unique_cnt)) {
                (void)total_cnt;
                globals.sst.clear();
                globals.sst.reserve(std::min<std::size_t>(unique_cnt, 1'000'000u));
                for (uint32_t u = 0; u < unique_cnt; ++u) {
                    std::string s;
                    if (!cur.read_biff8_rich_string(s)) break;
                    globals.sst.push_back(std::move(s));
                }
            }
        } else if (op == 0x00FDu && len >= 10) {
            // LABELSST: row(2), col(2), xf(2), sstIdx(4)
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint32_t idx = read_u32_le(p + 6);
            if (idx < globals.sst.size()) {
                put_cell(r, c, TabularCell::from_text(globals.sst[idx]));
            }
        } else if (op == 0x0205u && len >= 8) {
            // BOOLERR: row(2), col(2), xf(2), bBoolErr(1), fError(1)
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint8_t val = p[6];
            const uint8_t is_err = p[7];
            if (is_err != 0) {
                put_cell(r, c, TabularCell::from_text(biff_error_code_string(val)));
            } else {
                put_cell(r, c, TabularCell::from_number(val != 0 ? 1.0 : 0.0));
            }
        } else if ((op == 0x0006u || op == 0x0406u || op == 0x0206u) && len >= 14) {
            // FORMULA: row(2), col(2), xf(2), result(8), ...
            const uint16_t r = read_u16_le(p);
            const uint16_t c = read_u16_le(p + 2);
            const uint16_t xf = read_u16_le(p + 4);
            if (p[12] == 0xFFu && p[13] == 0xFFu) {
                const uint8_t kind = p[6];
                if (kind == 0x00u) {
                    // Cached string result follows in next STRING (0x0207) record.
                    pending_formula_rc = std::pair<std::size_t, std::size_t>{r, c};
                } else if (kind == 0x01u) {
                    put_cell(r, c, TabularCell::from_number(p[8] != 0 ? 1.0 : 0.0));
                } else if (kind == 0x02u) {
                    put_cell(r, c, TabularCell::from_text(biff_error_code_string(p[8])));
                } else if (kind == 0x03u) {
                    put_cell(r, c, TabularCell::from_text(std::string()));
                }
            } else {
                double v = 0.0;
                std::memcpy(&v, p + 6, sizeof(double));
                put_cell(r, c, make_num_or_date(v, xf));
            }
        } else if (op == 0x0207u && len >= 2) {
            // STRING: cached string result for preceding FORMULA record (supports CONTINUE)
            auto segs = gather_with_continues(bytes, p, len, pos);
            if (pending_formula_rc.has_value()) {
                const uint16_t cch = read_u16_le(p);
                std::string s;
                if (segs.size() == 1 && len == 2u + cch) {
                    append_latin1_to_utf8(s, p + 2, cch);
                    put_cell(pending_formula_rc->first, pending_formula_rc->second,
                             TabularCell::from_text(std::move(s)));
                } else {
                    BiffSegCursor cur{std::move(segs), 0, 0};
                    if (cur.read_biff8_rich_string(s)) {
                        put_cell(pending_formula_rc->first, pending_formula_rc->second,
                                 TabularCell::from_text(std::move(s)));
                    }
                }
                pending_formula_rc.reset();
            }
        }
    }

    TabularTable table;
    table.format = TabularFormat::Biff;
    if (max_r == 0 || max_c == 0) return table;
    // Row and column indices are raw uint16 fields: a single record at
    // (65535, 65535) would otherwise ask for 2^32 dense cells (~200 GB).
    if (!detail::dense_table_plausible(max_r, max_c, cells.size())) {
        return detail::sparse_table_error("XLS (BIFF)", max_r, max_c, cells.size());
    }
    table.rows.resize(max_r, std::vector<TabularCell>(max_c));
    for (const auto& [rc, val] : cells) {
        table.rows[rc.first][rc.second] = val;
    }
    return table;
}

Result<TabularTable> parse_biff(std::span<const uint8_t> bytes) try {
    return parse_biff_sheet(bytes, std::nullopt, false);
} GS_IO_CATCH_ALLOC("parse_biff")

Result<std::vector<uint8_t>> write_biff8(const TabularTable& table) {
    std::vector<uint8_t> out;
    // BOF (0x0809), len 16, version 0x0600 (BIFF8), type 0x0010 (Worksheet)
    append_u16_le(out, 0x0809);
    append_u16_le(out, 16);
    append_u16_le(out, 0x0600);
    append_u16_le(out, 0x0010);
    out.insert(out.end(), 12, 0);

    auto emit_cell = [&](uint16_t r, uint16_t c, const TabularCell& cell) {
        if (cell.is_blank()) return;
        if (cell.is_number() || cell.is_datetime()) {
            append_u16_le(out, 0x0203);
            append_u16_le(out, 14);
            append_u16_le(out, r);
            append_u16_le(out, c);
            append_u16_le(out, 0);  // xf
            const std::size_t off = out.size();
            out.resize(off + 8);
            std::memcpy(out.data() + off, &cell.number, sizeof(double));
        } else {
            const uint16_t slen = static_cast<uint16_t>(std::min<std::size_t>(cell.text.size(), 32000));
            append_u16_le(out, 0x0204);
            append_u16_le(out, static_cast<uint16_t>(9 + slen));
            append_u16_le(out, r);
            append_u16_le(out, c);
            append_u16_le(out, 0);  // xf
            append_u16_le(out, slen);
            out.push_back(0);       // compressed 8-bit ASCII flag
            out.insert(out.end(), cell.text.begin(), cell.text.begin() + slen);
        }
    };

    uint16_t row_idx = 0;
    if (!table.headers.empty()) {
        for (std::size_t c = 0; c < table.headers.size(); ++c) {
            emit_cell(row_idx, static_cast<uint16_t>(c), TabularCell::from_text(table.headers[c]));
        }
        ++row_idx;
    }
    for (const auto& row : table.rows) {
        for (std::size_t c = 0; c < row.size(); ++c) {
            emit_cell(row_idx, static_cast<uint16_t>(c), row[c]);
        }
        ++row_idx;
    }

    // EOF (0x000A), len 0
    append_u16_le(out, 0x000A);
    append_u16_le(out, 0);
    return out;
}

Result<TabularTable> parse_clipboard_data(std::span<const uint8_t> bytes,
                                          const TabularImportOptions& opts) {
    if (bytes.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "clipboard payload is empty");
    }
    // 1. OLE2 CFBF / BIFF5 / BIFF8 binary detection
    if (is_ole2_cfbf(bytes)) {
        return parse_biff(bytes);
    }
    if (bytes.size() >= 8) {
        const uint16_t op = read_u16_le(bytes.data());
        const uint16_t len = read_u16_le(bytes.data() + 2);
        if ((op == 0x0809 || op == 0x0409 || op == 0x0209) && len >= 6 && len <= 32) {
            return parse_biff(bytes);
        }
    }

    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::string_view stripped = trim_ws(strip_bom_view(text));

    // 2. SYLK text detection ("ID;...")
    if (stripped.size() >= 3 && stripped.substr(0, 3) == "ID;") {
        return parse_sylk(text, opts);
    }

    // 3. Default clipboard TSV (or fallback to provided delimiters if no tabs exist)
    TabularImportOptions clip_opts = opts;
    if (text.find('\t') != std::string_view::npos) {
        clip_opts.delimiters = "\t";
    }
    auto res = parse_delimited_text(text, clip_opts);
    if (res && text.find('\t') != std::string_view::npos) {
        res->format = TabularFormat::Tsv;
    }
    return res;
}

// =============================================================================
//  File-level Auto-Detect Read & Write
// =============================================================================

TabularFormat detect_tabular_format(const std::filesystem::path& path) noexcept {
    const std::string ext = to_lower_ascii(path.extension().string());
    if (ext == ".csv") return TabularFormat::Csv;
    if (ext == ".tsv") return TabularFormat::Tsv;
    if (ext == ".dat") return TabularFormat::Dat;
    if (ext == ".txt") return TabularFormat::Txt;
    if (ext == ".slk" || ext == ".sylk") return TabularFormat::Sylk;
    if (ext == ".dbf") return TabularFormat::Dbf;
    return TabularFormat::Auto;
}

Result<TabularTable> read_tabular_file(const std::filesystem::path& path,
                                       const TabularImportOptions& opts) try {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return gs::core::make_error(ErrorCode::FileNotFound,
                                    "cannot open tabular file", path.string());
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());

    const TabularFormat fmt = detect_tabular_format(path);
    if (fmt == TabularFormat::Dbf) {
        return parse_dbf(bytes);
    }
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (fmt == TabularFormat::Sylk) {
        return parse_sylk(text, opts);
    }
    if (opts.mode == TabularImportMode::FixedWidth) {
        return parse_fixed_width_text(text, opts);
    }

    TabularImportOptions eff = opts;
    if (fmt == TabularFormat::Tsv && eff.delimiters == ",") {
        eff.delimiters = "\t";
    } else if (fmt == TabularFormat::Dat && eff.delimiters == ",") {
        eff.delimiters = " ,\t";
        eff.treat_consecutive_delimiters_as_one = true;
    }
    auto res = parse_delimited_text(text, eff);
    if (res && fmt != TabularFormat::Auto) {
        res->format = fmt;
    }
    return res;
} GS_IO_CATCH_ALLOC("read_tabular_file")

Result<void> write_tabular_file(const std::filesystem::path& path,
                                const TabularTable& table,
                                const TabularExportOptions& opts) {
    const TabularFormat fmt = detect_tabular_format(path);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return gs::core::make_error(ErrorCode::FileNotFound,
                                    "cannot write tabular file", path.string());
    }

    if (fmt == TabularFormat::Dbf) {
        auto bytes = write_dbf(table);
        if (!bytes) return bytes.error();
        ofs.write(reinterpret_cast<const char*>(bytes->data()),
                  static_cast<std::streamsize>(bytes->size()));
        ofs.flush();
        if (!ofs.good()) {
            return gs::core::make_error(ErrorCode::ParseError,
                                        "failed writing DBF tabular file", path.string());
        }
        return {};
    }
    if (fmt == TabularFormat::Sylk) {
        auto s = write_sylk(table);
        if (!s) return s.error();
        ofs.write(s->data(), static_cast<std::streamsize>(s->size()));
        ofs.flush();
        if (!ofs.good()) {
            return gs::core::make_error(ErrorCode::ParseError,
                                        "failed writing SYLK tabular file", path.string());
        }
        return {};
    }
    TabularExportOptions eff = opts;
    if (fmt == TabularFormat::Tsv && eff.delimiter == ',') eff.delimiter = '\t';
    auto s = write_delimited_text(table, eff);
    if (!s) return s.error();
    ofs.write(s->data(), static_cast<std::streamsize>(s->size()));
    ofs.flush();
    if (!ofs.good()) {
        return gs::core::make_error(ErrorCode::ParseError,
                                    "failed writing tabular file", path.string());
    }
    return {};
}

}  // namespace gs::io
