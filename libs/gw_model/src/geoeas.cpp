// geoeas.cpp — GeoEAS / GSLIB text codec for points and grids.
#include "gw/model/geoeas.hpp"

#include "file_io.hpp"
#include "gw/model/persistence.hpp"
#include "gw/model/utf8_path.hpp"

#include "gs/core/number_parse.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <utility>

namespace gw::geoeas {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Error parse_error(const std::string& what) {
    return make_gw_error(ErrorCode::ParseError, "gw.geoeas.parse", what);
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f' || c == ','; }

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front()) && s.front() != ',') s.remove_prefix(1);
    while (!s.empty() && is_space(s.back()) && s.back() != ',') s.remove_suffix(1);
    return s;
}

template <class F>
void for_each_token(std::string_view line, F&& f) {
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && is_space(line[i])) ++i;
        const std::size_t b = i;
        while (i < line.size() && !is_space(line[i])) ++i;
        if (i > b) f(line.substr(b, i - b));
    }
}

bool parse_number(std::string_view tok, double& out) {
    if (gs::core::parse_double_full(tok, out)) return true;
    // Fortran double-precision exponent: 1.5D+02
    std::string t(tok);
    for (auto& c : t)
        if (c == 'D' || c == 'd') c = 'E';
    return gs::core::parse_double_full(t, out);
}

double apply_missing(double v, const ReadOptions& o) {
    if (std::isnan(v)) return v;
    if (v < o.tmin || v >= o.tmax) return kNaN;
    for (double u : o.unest)
        if (v == u) return kNaN;
    return v;
}

// Line reader over a string or a stream.
class Lines {
public:
    explicit Lines(std::string_view text) : text_(text) {}
    explicit Lines(std::istream& in) : in_(&in) {}
    bool next(std::string_view& line) {
        ++lineno_;
        if (in_) {
            if (!std::getline(*in_, buf_)) return false;
            line = buf_;
            return true;
        }
        if (pos_ >= text_.size()) return false;
        const auto e = text_.find('\n', pos_);
        const auto end = e == std::string_view::npos ? text_.size() : e;
        line = text_.substr(pos_, end - pos_);
        pos_ = end + 1;
        return true;
    }
    [[nodiscard]] std::size_t lineno() const { return lineno_; }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
    std::istream* in_ = nullptr;
    std::string buf_;
    std::size_t lineno_ = 0;
};

struct Header {
    std::string title;
    std::vector<std::string> extra;
    std::vector<std::string> names;
};

Result<Header> read_header(Lines& lines) {
    Header h;
    std::string_view line;
    if (!lines.next(line)) return parse_error("empty file");
    h.title = std::string(trim(line));
    if (!lines.next(line)) return parse_error("missing variable count (line 2)");
    std::vector<std::string_view> toks;
    for_each_token(line, [&](std::string_view t) { toks.push_back(t); });
    double n = 0;
    if (toks.empty() || !parse_number(toks[0], n) || n < 1 || n != std::floor(n) || n > 100000)
        return parse_error("line 2 does not start with a variable count");
    for (std::size_t i = 1; i < toks.size(); ++i) h.extra.emplace_back(toks[i]);
    const auto nvar = static_cast<std::size_t>(n);
    for (std::size_t i = 0; i < nvar; ++i) {
        if (!lines.next(line)) return parse_error("missing variable name " + std::to_string(i + 1));
        h.names.emplace_back(trim(line));
    }
    return h;
}

// Streams the data records; calls f(column, value) for every value.
template <class F>
Result<std::size_t> read_values(Lines& lines, std::size_t nvar, F&& f) {
    std::string_view line;
    std::size_t count = 0;
    std::string bad;
    while (lines.next(line)) {
        for_each_token(line, [&](std::string_view t) {
            if (!bad.empty()) return;
            double v = 0;
            if (!parse_number(t, v)) {
                bad = "line " + std::to_string(lines.lineno()) + ": '" + std::string(t) + "' is not a number";
                return;
            }
            f(count % nvar, v);
            ++count;
        });
        if (!bad.empty()) return parse_error(bad);
    }
    if (count % nvar != 0)
        return parse_error(std::to_string(count) + " values are not a whole number of " + std::to_string(nvar) +
                           "-value records");
    return count / nvar;
}

Result<Table> parse_lines(Lines& lines, const ReadOptions& o) {
    auto h = read_header(lines);
    if (!h) return h.error();
    Table t;
    t.title = std::move(h->title);
    t.header_extra = std::move(h->extra);
    t.names = std::move(h->names);
    t.columns.resize(t.names.size());
    auto n = read_values(lines, t.names.size(),
                         [&](std::size_t c, double v) { t.columns[c].push_back(apply_missing(v, o)); });
    if (!n) return n.error();
    return t;
}

void append_number(std::string& out, double v, const WriteOptions& o) {
    char buf[64];
    if (std::isnan(v)) v = o.unest;
    if (o.precision <= 0) {   // shortest text that reads back as the same double (D-17)
        const auto r = std::to_chars(buf, buf + sizeof buf, v);
        out.append(buf, r.ptr);
        return;
    }
    const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::general,
                                 std::min(o.precision, 40));   // N-18: locale-free
    out.append(buf, r.ptr);
}

}  // namespace

// ---- tables -------------------------------------------------------------------------
Result<Table> parse(std::string_view text, const ReadOptions& o) {
    Lines lines(text);
    return parse_lines(lines, o);
}

Result<Table> read(const std::filesystem::path& p, const ReadOptions& o) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return make_gw_error(ErrorCode::FileNotFound, "gw.geoeas.not_found", generic_utf8_of(p) + ": cannot open");
    Lines lines(in);
    auto t = parse_lines(lines, o);
    if (!t) return make_gw_error(t.error().code, detail_code(t.error()),
                                 generic_utf8_of(p) + ": " + t.error().message);
    return t;
}

std::string format(const Table& t, const WriteOptions& o) {
    std::string out = t.title + "\n" + std::to_string(t.names.size());
    for (const auto& e : t.header_extra) out += " " + e;
    out += "\n";
    for (const auto& n : t.names) out += n + "\n";
    const std::size_t rows = t.rows();
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < t.columns.size(); ++c) {
            if (c) out += ' ';
            append_number(out, r < t.columns[c].size() ? t.columns[c][r] : kNaN, o);
        }
        out += '\n';
    }
    return out;
}

Result<void> write(const std::filesystem::path& p, const Table& t, const WriteOptions& o) {
    for (const auto& c : t.columns)
        if (c.size() != t.rows())
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.ragged", "columns differ in length");
    if (t.columns.size() != t.names.size())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.ragged", "names and columns differ in count");
    const std::string text = format(t, o);
    return persistence::write_file_atomic(p, std::as_bytes(std::span<const char>(text.data(), text.size())));
}

// ---- points ---------------------------------------------------------------------------
Result<Dataset> to_dataset(const Table& t, const PointSpec& s) {
    const std::size_t ncol = t.names.size();
    auto check = [&](const std::optional<std::size_t>& i, const char* what) -> Result<void> {
        if (i && *i >= ncol)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.bad_column",
                                 std::string(what) + " column " + std::to_string(*i) + " out of range");
        return {};
    };
    if (auto r = check(s.x, "x"); !r) return r.error();
    if (auto r = check(s.y, "y"); !r) return r.error();
    if (auto r = check(s.z, "z"); !r) return r.error();
    for (auto v : s.variables)
        if (auto r = check(v, "variable"); !r) return r.error();

    Dataset ds;
    ds.name = s.name.empty() ? t.title : s.name;
    for (std::size_t c = 0; c < ncol; ++c) ds.columns.push_back(Column{t.names[c], t.columns[c]});
    if (s.x) ds.roles[ColumnRole::X] = {*s.x};
    if (s.y) ds.roles[ColumnRole::Y] = {*s.y};
    if (s.z) ds.roles[ColumnRole::Z] = {*s.z};
    std::vector<std::size_t> vars = s.variables;
    if (vars.empty())
        for (std::size_t c = 0; c < ncol; ++c)
            if (c != s.x && c != s.y && c != s.z) vars.push_back(c);
    if (!vars.empty()) ds.roles[ColumnRole::Variable] = vars;
    if (s.origin_shift) {
        const auto& sh = *s.origin_shift;
        const std::optional<std::size_t> axes[3] = {s.x, s.y, s.z};
        for (int a = 0; a < 3; ++a)
            if (axes[a])
                for (auto& v : ds.columns[*axes[a]].values) v += sh[static_cast<std::size_t>(a)];
        ds.origin_shift = sh;
    }
    return ds;
}

Result<Dataset> read_points(const std::filesystem::path& p, const PointSpec& s, const ReadOptions& o) {
    auto t = read(p, o);
    if (!t) return t.error();
    return to_dataset(*t, s);
}

Result<Table> from_dataset(const Dataset& ds, const PointExport& e) {
    Table t;
    t.title = e.title.empty() ? ds.name : e.title;
    std::vector<std::size_t> cols = e.columns;
    if (cols.empty())
        for (std::size_t c = 0; c < ds.columns.size(); ++c) cols.push_back(c);
    auto role_axis = [&](std::size_t c) -> int {
        const ColumnRole axes[3] = {ColumnRole::X, ColumnRole::Y, ColumnRole::Z};
        for (int a = 0; a < 3; ++a) {
            auto it = ds.roles.find(axes[a]);
            if (it != ds.roles.end() && !it->second.empty() && it->second.front() == c) return a;
        }
        return -1;
    };
    for (auto c : cols) {
        if (c >= ds.columns.size())
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.bad_column",
                                 "dataset column " + std::to_string(c) + " out of range");
        std::vector<double> v = ds.columns[c].values;
        const int axis = role_axis(c);
        if (e.apply_origin_shift && ds.origin_shift && axis >= 0) {
            const double sh = (*ds.origin_shift)[static_cast<std::size_t>(axis)];
            for (auto& x : v) x -= sh;
        }
        t.names.push_back(ds.columns[c].name);
        t.columns.push_back(std::move(v));
    }
    for (const auto& wn : e.weight_sets) {
        const WeightSet* w = ds.weight_set(wn);
        if (!w)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.bad_column", "no weight set '" + wn + "'");
        if (w->w.size() != ds.row_count())
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.ragged", "weight set length differs");
        t.names.push_back(w->name);
        t.columns.push_back(w->w);
    }
    return t;
}

Result<void> write_points(const std::filesystem::path& p, const Dataset& ds, const PointExport& e,
                          const WriteOptions& o) {
    auto t = from_dataset(ds, e);
    if (!t) return t.error();
    return write(p, *t, o);
}

// ---- grids -------------------------------------------------------------------------------
Result<Grid> to_grid(const Table& t, const GridDef& def) {
    if (auto v = def.validate(); !v) return v.error();
    if (static_cast<std::int64_t>(t.rows()) != def.cell_count())
        return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.grid_size",
                             std::to_string(t.rows()) + " rows, grid has " + std::to_string(def.cell_count()) +
                                 " cells");
    Grid g;
    g.def = def;
    g.band_names = t.names;
    g.bands = t.columns;
    return g;
}

Result<Grid> read_grid(const std::filesystem::path& p, const GridDef& def, const ReadOptions& o) {
    auto t = read(p, o);
    if (!t) return t.error();
    return to_grid(*t, def);
}

Result<Table> from_grid(const Grid& g, std::string title) {
    if (auto v = g.validate(); !v) return v.error();
    Table t;
    t.title = title.empty() ? std::string("grid") : std::move(title);
    t.header_extra = {std::to_string(g.def.nx), std::to_string(g.def.ny), std::to_string(g.def.nz)};
    t.names = g.band_names;
    t.columns = g.bands;
    return t;
}

Result<void> write_grid(const std::filesystem::path& p, const Grid& g, const WriteOptions& o) {
    auto t = from_grid(g);
    if (!t) return t.error();
    return write(p, *t, o);
}

Result<GridStack> read_realizations(const std::filesystem::path& p, const GridDef& def, std::int64_t nreal,
                                    std::size_t column, const std::filesystem::path& storage, const ReadOptions& o) {
    if (auto v = def.validate(); !v) return v.error();
    const auto cells = static_cast<std::size_t>(def.cell_count());
    auto open_stream = [&](std::ifstream& in) -> Result<void> {
        in.open(p, std::ios::binary);
        if (!in) return make_gw_error(ErrorCode::FileNotFound, "gw.geoeas.not_found", generic_utf8_of(p) + ": cannot open");
        return {};
    };
    std::size_t nvar = 0;
    if (nreal <= 0) {   // first pass: count records
        std::ifstream in;
        if (auto r = open_stream(in); !r) return r.error();
        Lines lines(in);
        auto h = read_header(lines);
        if (!h) return h.error();
        nvar = h->names.size();
        auto n = read_values(lines, nvar, [](std::size_t, double) {});
        if (!n) return n.error();
        if (*n == 0 || *n % cells != 0)
            return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.grid_size",
                                 std::to_string(*n) + " records are not a multiple of " + std::to_string(cells) + " cells");
        nreal = static_cast<std::int64_t>(*n / cells);
    }
    std::ifstream in;
    if (auto r = open_stream(in); !r) return r.error();
    Lines lines(in);
    auto h = read_header(lines);
    if (!h) return h.error();
    nvar = h->names.size();
    if (column >= nvar)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.bad_column", "column out of range");
    auto stack = GridStack::create(def, nreal, storage);
    if (!stack) return stack.error();
    std::vector<float> buf;
    buf.reserve(cells);
    std::int64_t ireal = 0;
    Result<void> werr;
    auto n = read_values(lines, nvar, [&](std::size_t c, double v) {
        if (c != column || !werr) return;
        if (ireal >= nreal) return;   // extra records are reported below
        buf.push_back(static_cast<float>(apply_missing(v, o)));
        if (buf.size() == cells) {
            werr = stack->write(ireal++, buf);
            buf.clear();
        }
    });
    if (!n) return n.error();
    if (!werr) return werr.error();
    if (*n != cells * static_cast<std::size_t>(nreal))
        return make_gw_error(ErrorCode::InvalidArgument, "gw.geoeas.grid_size",
                             std::to_string(*n) + " records, expected " + std::to_string(cells) + " x " +
                                 std::to_string(nreal));
    return stack;
}

}  // namespace gw::geoeas
