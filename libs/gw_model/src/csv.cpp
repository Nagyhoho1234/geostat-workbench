// csv.cpp — delimited text import of point data (gw/model/csv.hpp).
#include "gw/model/csv.hpp"

#include "gs/core/number_parse.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

namespace gw::csv {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr std::size_t kSniffLines = 50;

Error parse_error(const std::string& what) { return make_gw_error(ErrorCode::ParseError, "gw.csv.parse", what); }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

char delimiter_char(Delimiter d) {
    switch (d) {
        case Delimiter::Comma: return ',';
        case Delimiter::Semicolon: return ';';
        case Delimiter::Tab: return '\t';
        default: return ' ';
    }
}

// Physical lines (for sniffing) without line breaks, blank lines dropped.
std::vector<std::string_view> sniff_lines(std::string_view text, std::size_t skip, std::size_t max) {
    std::vector<std::string_view> out;
    std::size_t pos = 0, line = 0;
    while (pos < text.size() && out.size() < max) {
        std::size_t e = text.find('\n', pos);
        if (e == std::string_view::npos) e = text.size();
        std::string_view l = text.substr(pos, e - pos);
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        if (line++ >= skip && !trim(l).empty()) out.push_back(l);
        pos = e + 1;
    }
    return out;
}

std::size_t count_outside_quotes(std::string_view l, char c) {
    std::size_t n = 0;
    bool q = false;
    for (char ch : l) {
        if (ch == '"') q = !q;
        else if (!q && ch == c) ++n;
    }
    return n;
}

Delimiter sniff_delimiter(const std::vector<std::string_view>& lines) {
    if (lines.empty()) return Delimiter::Comma;
    const std::array<Delimiter, 3> order = {Delimiter::Tab, Delimiter::Semicolon, Delimiter::Comma};
    Delimiter best = Delimiter::Whitespace;
    std::size_t best_count = 0;
    for (Delimiter d : order) {
        const char c = delimiter_char(d);
        const std::size_t first = count_outside_quotes(lines.front(), c);
        if (first == 0) continue;
        bool consistent = true;
        for (std::string_view l : lines)
            if (count_outside_quotes(l, c) != first) consistent = false;
        // N-19: the first consistent delimiter in Tab > Semicolon > Comma order
        // wins. Decimal commas ("1,5;2,5;3,5") give more commas than
        // semicolons, so "most occurrences" picked the comma.
        if (consistent && best_count == 0) {
            best = d;
            best_count = first;
        }
    }
    if (best_count > 0) return best;
    // No consistent count: the character found most often on the first line.
    for (Delimiter d : order)
        if (count_outside_quotes(lines.front(), delimiter_char(d)) > 0) return d;
    return Delimiter::Whitespace;
}

// Splits the whole text into records of fields (quotes honoured).
Result<std::vector<std::vector<std::string>>> split_records(std::string_view text, Delimiter d, std::size_t skip) {
    std::vector<std::vector<std::string>> rows;
    std::size_t pos = 0;
    for (std::size_t s = 0; s < skip && pos < text.size(); ++s) {
        const std::size_t e = text.find('\n', pos);
        pos = e == std::string_view::npos ? text.size() : e + 1;
    }
    const char dc = delimiter_char(d);
    const bool blanks = d == Delimiter::Whitespace;
    std::vector<std::string> row;
    std::string field;
    bool in_quotes = false, quoted = false, field_started = false;
    std::size_t line_no = skip + 1;
    auto end_field = [&] {
        row.push_back(quoted ? field : std::string(trim(field)));
        field.clear();
        quoted = false;
        field_started = false;
    };
    auto end_row = [&] {
        if (blanks) {
            if (field_started || quoted) end_field();
        } else {
            end_field();
        }
        bool blank = true;
        for (const auto& f : row)
            if (!f.empty()) blank = false;
        if (!blank || row.size() > 1) rows.push_back(std::move(row));
        row.clear();
    };
    for (; pos < text.size(); ++pos) {
        const char c = text[pos];
        if (in_quotes) {
            if (c == '"') {
                if (pos + 1 < text.size() && text[pos + 1] == '"') {
                    field += '"';
                    ++pos;
                } else {
                    in_quotes = false;
                }
            } else {
                if (c == '\n') ++line_no;
                field += c;
            }
            continue;
        }
        if (c == '"' && trim(field).empty() && !quoted) {
            field.clear();
            in_quotes = quoted = field_started = true;
        } else if (c == '\n') {
            end_row();
            ++line_no;
        } else if (c == '\r') {
            continue;
        } else if (blanks ? (c == ' ' || c == '\t') : c == dc) {
            if (blanks) {
                if (field_started || quoted) end_field();
            } else {
                end_field();
            }
        } else {
            if (quoted) {   // text after a closing quote: blanks dropped, the rest kept (lenient)
                if (c != ' ' && c != '\t') field += c;
                continue;
            }
            field += c;
            field_started = true;
        }
    }
    if (in_quotes) return parse_error("unterminated quoted field (line " + std::to_string(line_no) + ")");
    if (!field.empty() || field_started || quoted || !row.empty()) end_row();
    // A blank-line-only row (single empty field) was dropped by end_row.
    return rows;
}

std::optional<double> to_number(std::string_view f, DecimalPoint dp) {
    f = trim(f);
    if (f.empty()) return std::nullopt;
    std::string s(f);
    if (dp == DecimalPoint::Comma) {
        if (s.find('.') != std::string::npos) return std::nullopt;   // 1.234,5 thousands not supported
        std::replace(s.begin(), s.end(), ',', '.');
    } else if (s.find(',') != std::string::npos) {
        return std::nullopt;
    }
    for (char& c : s)
        if (c == 'D' || c == 'd') c = 'E';   // Fortran exponents
    const auto r = gs::core::parse_double_prefix(s);
    if (!r.ok || r.consumed != s.size()) return std::nullopt;
    return r.value;
}

bool looks_comma_decimal(std::string_view f) {
    f = trim(f);
    if (!f.empty() && (f.front() == '-' || f.front() == '+')) f.remove_prefix(1);
    const auto c = f.find(',');
    if (c == std::string_view::npos || c == 0 || c + 1 >= f.size()) return false;
    if (f.find(',', c + 1) != std::string_view::npos || f.find('.') != std::string_view::npos) return false;
    for (std::size_t i = 0; i < f.size(); ++i)
        if (i != c && !std::isdigit(static_cast<unsigned char>(f[i])) && f[i] != 'e' && f[i] != 'E' && f[i] != '-' &&
            f[i] != '+')
            return false;
    return true;
}

bool looks_dot_decimal(std::string_view f) {
    f = trim(f);
    const auto d = f.find('.');
    return d != std::string_view::npos && f.find(',') == std::string_view::npos && to_number(f, DecimalPoint::Dot);
}

struct Missing {
    std::vector<std::string> text;    // lower-case tokens
    std::vector<double> numbers;      // tokens that are numbers
    bool matches(std::string_view f, std::optional<double> value) const {
        f = trim(f);
        if (f.empty()) return true;
        const std::string l = lower(f);
        for (const auto& t : text)
            if (t == l) return true;
        if (value)
            for (double n : numbers)
                if (*value == n) return true;
        return false;
    }
};

}  // namespace

std::string_view delimiter_name(Delimiter d) noexcept {
    switch (d) {
        case Delimiter::Auto: return "auto";
        case Delimiter::Comma: return "comma";
        case Delimiter::Semicolon: return "semicolon";
        case Delimiter::Tab: return "tab";
        case Delimiter::Whitespace: return "whitespace";
    }
    return "auto";
}

std::optional<Delimiter> delimiter_from_name(std::string_view n) noexcept {
    if (n == "auto") return Delimiter::Auto;
    if (n == "comma" || n == ",") return Delimiter::Comma;
    if (n == "semicolon" || n == ";") return Delimiter::Semicolon;
    if (n == "tab" || n == "\\t" || n == "\t") return Delimiter::Tab;
    if (n == "whitespace" || n == "space" || n == "blank" || n == " ") return Delimiter::Whitespace;
    return std::nullopt;
}

std::string_view decimal_name(DecimalPoint d) noexcept {
    switch (d) {
        case DecimalPoint::Auto: return "auto";
        case DecimalPoint::Dot: return "dot";
        case DecimalPoint::Comma: return "comma";
    }
    return "auto";
}

std::optional<DecimalPoint> decimal_from_name(std::string_view n) noexcept {
    if (n == "auto") return DecimalPoint::Auto;
    if (n == "dot" || n == "." || n == "point") return DecimalPoint::Dot;
    if (n == "comma" || n == ",") return DecimalPoint::Comma;
    return std::nullopt;
}

Result<Parsed> parse(std::string_view text, const ReadOptions& o) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3);
    Parsed out;
    const auto lines = sniff_lines(text, o.skip_lines, kSniffLines);
    if (lines.empty()) return parse_error("the file holds no data");
    out.delimiter = o.delimiter == Delimiter::Auto ? sniff_delimiter(lines) : o.delimiter;
    if (out.delimiter == Delimiter::Comma && o.decimal == DecimalPoint::Comma)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.csv.options",
                             "a comma cannot be both the delimiter and the decimal point");

    auto rows_r = split_records(text, out.delimiter, o.skip_lines);
    if (!rows_r) return rows_r.error();
    auto& rows = *rows_r;
    if (rows.empty()) return parse_error("the file holds no data");

    Missing missing;
    for (const auto& t : o.missing) {
        const auto tt = trim(t);
        if (tt.empty()) continue;
        missing.text.push_back(lower(tt));
        if (auto v = to_number(tt, DecimalPoint::Dot)) missing.numbers.push_back(*v);
        else if (auto w = to_number(tt, DecimalPoint::Comma)) missing.numbers.push_back(*w);
    }

    // Decimal point.
    if (o.decimal != DecimalPoint::Auto) {
        out.decimal = o.decimal;
    } else if (out.delimiter == Delimiter::Comma) {
        out.decimal = DecimalPoint::Dot;
    } else {
        bool comma = false, dot = false;
        for (std::size_t r = 0; r < rows.size() && r < kSniffLines; ++r)
            for (const auto& f : rows[r]) {
                comma = comma || looks_comma_decimal(f);
                dot = dot || looks_dot_decimal(f);
            }
        out.decimal = comma && !dot ? DecimalPoint::Comma : DecimalPoint::Dot;
    }

    // Header.
    auto is_value = [&](const std::string& f) {
        const auto v = to_number(f, out.decimal);
        return v.has_value() || missing.matches(f, v);
    };
    if (o.header) {
        out.header = *o.header;
    } else {
        out.header = false;
        for (const auto& f : rows.front())
            if (!trim(f).empty() && !is_value(f)) out.header = true;
    }

    std::size_t ncol = 0;
    for (const auto& r : rows) ncol = std::max(ncol, r.size());
    std::vector<std::string> names;
    std::size_t first = 0;
    if (out.header) {
        names = rows.front();
        first = 1;
        if (rows.size() > 1) {
            std::size_t data_cols = 0;
            for (std::size_t r = 1; r < rows.size(); ++r) data_cols = std::max(data_cols, rows[r].size());
            if (data_cols > names.size())
                return parse_error("data rows have " + std::to_string(data_cols) + " fields, the header " +
                                   std::to_string(names.size()));
        }
        ncol = names.size();
    }
    names.resize(ncol);
    for (std::size_t c = 0; c < ncol; ++c) {
        names[c] = std::string(trim(names[c]));
        if (names[c].empty()) names[c] = "col" + std::to_string(c + 1);
    }

    std::vector<std::vector<double>> cols(ncol);
    std::vector<bool> text_col(ncol, false);
    // N-50: missing cells per column; text columns are dropped, so theirs are not counted.
    std::vector<std::size_t> missing_in(ncol, 0);
    for (auto& c : cols) c.reserve(rows.size() - first);
    for (std::size_t r = first; r < rows.size(); ++r) {
        const auto& row = rows[r];
        if (row.size() > ncol)
            return parse_error("row " + std::to_string(r + 1 - first) + " has " + std::to_string(row.size()) +
                               " fields, expected " + std::to_string(ncol));
        for (std::size_t c = 0; c < ncol; ++c) {
            if (c >= row.size()) {
                cols[c].push_back(kNaN);
                ++missing_in[c];
                continue;
            }
            const auto v = to_number(row[c], out.decimal);
            if (missing.matches(row[c], v)) {
                cols[c].push_back(kNaN);
                ++missing_in[c];
            } else if (v) {
                cols[c].push_back(*v);
            } else {
                text_col[c] = true;
                cols[c].push_back(kNaN);
            }
        }
    }
    for (std::size_t c = 0; c < ncol; ++c) {
        if (text_col[c]) {
            out.text_columns.push_back(names[c]);
            continue;
        }
        out.missing_cells += missing_in[c];
        out.table.names.push_back(names[c]);
        out.table.columns.push_back(std::move(cols[c]));
    }
    if (out.table.names.empty()) return parse_error("no numeric column");
    return out;
}

Result<Parsed> read(const std::filesystem::path& p, const ReadOptions& o) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_gw_error(ErrorCode::FileNotFound, "gw.csv.not_found", p.generic_string() + ": cannot open");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto r = parse(text, o);
    if (!r) return make_gw_error(r.error().code, detail_code(r.error()), p.generic_string() + ": " + r.error().message);
    return r;
}

namespace {
bool name_matches(const std::string& raw, std::initializer_list<const char*> exact,
                  std::initializer_list<const char*> prefix) {
    const std::string n = lower(trim(raw));
    for (const char* e : exact)
        if (n == e) return true;
    for (const char* p : prefix)
        if (n.rfind(p, 0) == 0) return true;
    return false;
}
}  // namespace

DetectedColumns detect_coordinates(const std::vector<std::string>& names) {
    DetectedColumns d;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!d.x && name_matches(names[i], {"x", "xx", "xcoord", "easting"}, {"x ", "x-", "x_", "x(", "xloc", "x loc", "east"}))
            d.x = i;
        else if (!d.y && name_matches(names[i], {"y", "yy", "ycoord", "northing"},
                                      {"y ", "y-", "y_", "y(", "yloc", "y loc", "north"}))
            d.y = i;
        else if (!d.z && name_matches(names[i], {"z", "zz", "zcoord"},
                                      {"z ", "z-", "z_", "z(", "zloc", "z loc", "elev", "depth"}))
            d.z = i;
    }
    if (!d.x && !d.y && names.size() >= 3) {
        d.x = 0;
        d.y = 1;
    }
    // D-14: "x, y, elevation" (a Surfer-style surface file) keeps the Z-named column as
    // its only variable instead of becoming a 3D dataset without variables.
    if (d.z) {
        std::size_t coords = 0;
        for (const auto& c : {d.x, d.y, d.z}) coords += c ? 1 : 0;
        if (names.size() <= coords) d.z.reset();
    }
    return d;
}

std::optional<std::size_t> find_column(const std::vector<std::string>& names, std::string_view key) {
    const std::string k = lower(trim(key));
    for (std::size_t i = 0; i < names.size(); ++i)
        if (lower(trim(names[i])) == k) return i;
    if (!k.empty() && std::all_of(k.begin(), k.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        // N-20: std::stoul threw out_of_range (gwb aborted) on long digit strings.
        std::size_t n = 0;
        const auto r = std::from_chars(k.data(), k.data() + k.size(), n);
        if (r.ec == std::errc() && r.ptr == k.data() + k.size() && n >= 1 && n <= names.size()) return n - 1;
    }
    return std::nullopt;
}

Result<Dataset> to_dataset(const Parsed& p, const geoeas::PointSpec& spec) {
    geoeas::PointSpec s = spec;
    const DetectedColumns det = detect_coordinates(p.table.names);
    if (!s.x) s.x = det.x;
    if (!s.y) s.y = det.y;
    if (!s.x || !s.y)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.csv.column", "X and Y columns are required");
    if (*s.x == *s.y || (s.z && (*s.z == *s.x || *s.z == *s.y)))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.csv.column", "X, Y and Z must be different columns");
    std::erase_if(s.variables, [&](std::size_t v) { return v == *s.x || v == *s.y || (s.z && v == *s.z); });
    return geoeas::to_dataset(p.table, s);
}

Result<Dataset> read_points(const std::filesystem::path& path, geoeas::PointSpec spec, const ReadOptions& o) {
    auto p = read(path, o);
    if (!p) return p.error();
    if (spec.name.empty()) spec.name = path.stem().string();
    return to_dataset(*p, spec);
}

}  // namespace gw::csv
