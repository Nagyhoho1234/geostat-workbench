// =============================================================================
//  gs_io/src/bln_codec.cpp — Surfer ASCII .BLN codec implementation
//  (Task T-027; Doc 04 §3, Spec Ch. 4 & 7).
//
//  See bln_codec.hpp for the full syntax and the reader tolerances.
// =============================================================================

#include "bln_codec.hpp"
#include "gs_io_internal.hpp"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::io {

namespace {

using gs::core::ErrorCode;
using gs::core::Point3D;
using gs::core::Result;

// Builds an unexpected Error that converts to any Result<T>.
[[nodiscard]] gs::core::Unexpected<gs::core::Error> fail(ErrorCode code,
                                                         std::string message,
                                                         std::string detail = {}) {
    return gs::core::Unexpected<gs::core::Error>{
        gs::core::make_error(code, std::move(message), std::move(detail))};
}

inline bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

[[nodiscard]] std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

// Parses a whole double token in the "C" locale. Rejects NaN/Inf and
// trailing garbage.
[[nodiscard]] bool parse_double(std::string_view token, double& out) noexcept {
    token = trim(token);
    if (token.empty()) return false;
    // std::from_chars rejects a leading '+', which hand-edited / spreadsheet
    // exported BLN files occasionally contain.
    if (token.front() == '+') {
        token.remove_prefix(1);
        if (token.empty()) return false;
    }
    double value = 0.0;
    const char* first = token.data();
    const char* last = first + token.size();
    const auto res = gs::core::from_chars(first, last, value);
    if (res.ec != std::errc{} || res.ptr != last) return false;
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
}

// Parses a whole integer token (non-negative for lengths/flags).
[[nodiscard]] bool parse_int(std::string_view token, int& out) noexcept {
    token = trim(token);
    if (token.empty()) return false;
    int value = 0;
    const char* first = token.data();
    const char* last = first + token.size();
    const auto res = gs::core::from_chars(first, last, value);
    if (res.ec != std::errc{} || res.ptr != last) return false;
    out = value;
    return true;
}

// Drops any leading run of spaces and commas (never reports whether one was
// present). Used after a header token to reach the next field.
[[nodiscard]] std::string_view skip_separators(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size() && (is_space(s[i]) || s[i] == ',')) ++i;
    return s.substr(i);
}

// Reads the next coordinate token from a vertex line. Accepts comma and/or
// whitespace separation. Returns false when no token remains.
[[nodiscard]] bool next_token(std::string_view& line, std::string_view& token) noexcept {
    line = skip_separators(line);
    if (line.empty()) {
        token = {};
        return false;
    }
    std::size_t end = 0;
    while (end < line.size() && !is_space(line[end]) && line[end] != ',') ++end;
    token = line.substr(0, end);
    line = line.substr(end);
    return !token.empty();
}

// Inspects a header line and extracts <count>, <flag> (optional) and an
// optional quoted name. The header may be '<n>,<flag>', '<n> <flag>', '<n>',
// '<n>,"<name>"' or '<n>,<flag> "<name>"' (tolerant of extra blanks).
struct HeaderLine {
    int count{-1};
    int flag{1};
    bool flag_present{false};
    std::string name;
};

[[nodiscard]] Result<HeaderLine> parse_header(std::string_view line,
                                              std::size_t line_no,
                                              std::string_view source) {
    HeaderLine header;
    std::string_view rest = trim(line);
    const std::string where = source.empty()
                                  ? ("line " + std::to_string(line_no))
                                  : (std::string(source) + ":" + std::to_string(line_no));

    std::string_view token;
    if (!next_token(rest, token)) {
        return fail(ErrorCode::ParseError, "empty BLN header line", where);
    }
    if (!parse_int(token, header.count) || header.count < 0) {
        return fail(ErrorCode::ParseError,
                    "invalid BLN vertex count",
                    where + ": '" + std::string(token) + "'");
    }
    if (header.count < 1) {
        return fail(ErrorCode::ParseError,
                    "BLN vertex count must be at least 1",
                    where + ": got " + std::to_string(header.count));
    }

    // Everything after the count: optional flag, optional quoted name.
    // The flag may be comma or space separated from the count; when the next
    // character is a quote the flag was omitted and a name follows.
    rest = skip_separators(trim(rest));
    if (!rest.empty() && rest.front() != '"') {
        std::string_view flag_token;
        if (next_token(rest, flag_token)) {
            int flag = 0;
            if (!parse_int(flag_token, flag)) {
                return fail(ErrorCode::ParseError,
                            "invalid BLN blanking flag",
                            where + ": '" + std::string(flag_token) + "'");
            }
            if (flag != 0 && flag != 1) {
                return fail(ErrorCode::ParseError,
                            "BLN blanking flag must be 0 or 1",
                            where + ": '" + std::string(flag_token) + "'");
            }
            header.flag = flag;
            header.flag_present = true;
        }
        rest = skip_separators(trim(rest));
    }

    if (!rest.empty()) {
        if (rest.front() != '"') {
            // GW-ADAPT: bug fix ported from Gridding Studio 781b099 (qa/surfer-bf).
            // Unquoted name: Surfer writes headers like "2,1 35" (the contour
            // level as the object name) and accepts "2,1,Name". The rest of
            // the line, trailing whitespace removed, is the name.
            header.name = std::string(trim(rest));
            return header;
        }
        // Quoted name with "" escapes for an embedded quote. Tolerate a missing
        // closing quote at end of line (Surfer is lenient here).
        std::string name;
        std::size_t i = 1;
        bool closed = false;
        while (i < rest.size()) {
            const char c = rest[i];
            if (c == '"') {
                if (i + 1 < rest.size() && rest[i + 1] == '"') {
                    name.push_back('"');
                    i += 2;
                    continue;
                }
                closed = true;
                ++i;
                break;
            }
            name.push_back(c);
            ++i;
        }
        if (!closed) {
            return fail(ErrorCode::ParseError, "unterminated quoted BLN name", where);
        }
        const std::string_view tail = trim(rest.substr(i));
        if (!tail.empty()) {
            return fail(ErrorCode::ParseError,
                        "unexpected text after quoted BLN name",
                        where + ": '" + std::string(tail) + "'");
        }
        header.name = std::move(name);
    }

    return header;
}

// Parses one vertex line into x, y and an optional z.
struct VertexLine {
    double x{0.0}, y{0.0}, z{0.0};
    bool has_z{false};
};

[[nodiscard]] Result<VertexLine> parse_vertex_line(std::string_view line,
                                                   std::size_t line_no,
                                                   std::string_view source) {
    const std::string where = source.empty()
                                  ? ("line " + std::to_string(line_no))
                                  : (std::string(source) + ":" + std::to_string(line_no));
    VertexLine v;
    std::string_view rest = trim(line);
    std::string_view token;

    if (!next_token(rest, token) || !parse_double(token, v.x)) {
        return fail(ErrorCode::ParseError,
                    "invalid X coordinate in BLN vertex",
                    where + ": '" + std::string(trim(line)) + "'");
    }
    if (!next_token(rest, token) || !parse_double(token, v.y)) {
        return fail(ErrorCode::ParseError,
                    "invalid Y coordinate in BLN vertex",
                    where + ": '" + std::string(trim(line)) + "'");
    }
    if (next_token(rest, token)) {
        if (!parse_double(token, v.z)) {
            return fail(ErrorCode::ParseError,
                        "invalid Z coordinate in BLN vertex",
                        where + ": '" + std::string(trim(line)) + "'");
        }
        v.has_z = true;
        if (next_token(rest, token)) {
            return fail(ErrorCode::ParseError,
                        "too many columns in BLN vertex",
                        where + ": '" + std::string(trim(line)) + "'");
        }
    }
    return v;
}

[[nodiscard]] bool same_xy(const Point3D& a, const Point3D& b) noexcept {
    return a.x == b.x && a.y == b.y;
}

// Splits a raw vertex run (as read from the file between two header lines) into
// the outer ring and optional island/lake rings for a polygon object.
//
// Surfer's complex-polygon convention:
//   <outer closed ring, p0 .. p0>
//   <sub-ring closed on its own start vertex>
//   <outer start vertex p0>   (returns to the outer ring start)
//   ... more sub-rings ...
//   <outer start vertex p0>   (optional trailing return, as in the spec
//                              example where the last line repeats p0)
void split_polygon_rings(const std::vector<Point3D>& raw,
                         BlnObject& object) {
    object.vertices.clear();
    object.inner_rings.clear();

    if (raw.size() < 2) {
        object.vertices = raw;
        return;
    }

    const Point3D& start = raw.front();
    // The first ring ends at the first vertex (after index 0) equal to start.
    std::size_t ring_end = raw.size() - 1;
    for (std::size_t i = 1; i < raw.size(); ++i) {
        if (same_xy(raw[i], start)) {
            ring_end = i;
            break;
        }
    }
    object.vertices.assign(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(ring_end) + 1);
    if (ring_end == raw.size() - 1) return;

    // Remaining vertices form sub-rings, each followed by a return to the
    // outer start vertex (which acts as a separator). Skip separators and
    // collect each sub-ring up to its own closing vertex.
    std::size_t i = ring_end + 1;
    while (i < raw.size()) {
        if (same_xy(raw[i], start)) {
            ++i;
            continue;
        }
        std::vector<Point3D> ring;
        ring.push_back(raw[i]);
        ++i;
        while (i < raw.size()) {
            if (ring.size() >= 2 && same_xy(raw[i], ring.front())) {
                ring.push_back(raw[i]);
                ++i;
                break;
            }
            if (same_xy(raw[i], start)) {
                // Return to the outer start before this ring closed: stop here.
                break;
            }
            ring.push_back(raw[i]);
            ++i;
        }
        if (ring.size() >= 2) object.inner_rings.push_back(std::move(ring));
    }
}

// Formats a double with shortest round-trip precision, "C" locale.
[[nodiscard]] std::string format_double(double v) {
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec != std::errc{}) return "0";
    return std::string(buf, res.ptr);
}

}  // namespace

// --- Geometry / role helpers ---------------------------------------------------

BlnKind classify_bln(const BlnFile& file) noexcept {
    bool any_z = false;
    bool any_polygon = false;
    for (const BlnObject& o : file.objects) {
        if (o.has_z) any_z = true;
        if (o.type == BlnGeometryType::Polygon) any_polygon = true;
    }
    if (any_z) return BlnKind::Breakline;
    if (any_polygon) return BlnKind::Blanking;
    return file.objects.empty() ? BlnKind::Blanking : BlnKind::Fault;
}

// --- parse_bln -----------------------------------------------------------------

Result<BlnFile> parse_bln(std::string_view text, std::string_view source_name) try {
    BlnFile file;

    // Strip a UTF-8 BOM if present.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    std::size_t pos = 0;
    std::size_t line_no = 0;

    auto next_line = [&]() -> std::string_view {
        if (pos >= text.size()) return {};
        std::size_t end = text.find('\n', pos);
        std::string_view line;
        if (end == std::string_view::npos) {
            line = text.substr(pos);
            pos = text.size();
        } else {
            line = text.substr(pos, end - pos);
            pos = end + 1;
        }
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        return line;
    };

    auto skip_blank = [&]() -> std::string_view {
        while (pos < text.size()) {
            std::string_view line = next_line();
            if (!trim(line).empty()) return line;
        }
        return {};
    };

    while (pos < text.size()) {
        std::string_view header_line = skip_blank();
        if (header_line.empty()) break;

        const Result<HeaderLine> header = parse_header(header_line, line_no, source_name);
        if (!header) return gs::core::Unexpected<gs::core::Error>{header.error()};

        const std::size_t header_line_no = line_no;
        // Collect exactly `count` vertex lines. Blank lines inside a vertex
        // block are tolerated and skipped.
        std::vector<VertexLine> raw_vertices;
        // The vertex count comes from the file: every vertex line needs at
        // least "x,y" (3 bytes) plus a newline except possibly the last one,
        // so reject counts the remaining text cannot hold before reserving.
        if (header->count > 0 &&
            !detail::plausible_count(static_cast<std::uint64_t>(header->count), 4,
                                     static_cast<std::uint64_t>(text.size() - pos) + 1)) {
            const std::string where =
                source_name.empty()
                    ? ("line " + std::to_string(header_line_no))
                    : (std::string(source_name) + ":" + std::to_string(header_line_no));
            return fail(ErrorCode::ParseError,
                        "unexpected end of BLN file while reading vertices",
                        where + ": header declares " + std::to_string(header->count) +
                            " vertices but only " + std::to_string(text.size() - pos) +
                            " bytes remain");
        }
        raw_vertices.reserve(static_cast<std::size_t>(header->count));
        while (static_cast<int>(raw_vertices.size()) < header->count) {
            if (pos >= text.size()) {
                const std::string where =
                    source_name.empty()
                        ? ("line " + std::to_string(header_line_no))
                        : (std::string(source_name) + ":" + std::to_string(header_line_no));
                return fail(ErrorCode::ParseError,
                            "unexpected end of BLN file while reading vertices",
                            where + ": expected " + std::to_string(header->count) +
                                " vertices, got " + std::to_string(raw_vertices.size()));
            }
            const std::string_view line = next_line();
            if (trim(line).empty()) continue;
            const Result<VertexLine> v = parse_vertex_line(line, line_no, source_name);
            if (!v) return gs::core::Unexpected<gs::core::Error>{v.error()};
            raw_vertices.push_back(*v);
        }

        // Column consistency within one object: either all 2D or all 3D.
        bool any_z = false;
        bool all_z = true;
        for (const VertexLine& v : raw_vertices) {
            if (v.has_z) any_z = true;
            else all_z = false;
        }
        if (any_z && !all_z) {
            const std::string where =
                source_name.empty()
                    ? ("line " + std::to_string(header_line_no))
                    : (std::string(source_name) + ":" + std::to_string(header_line_no));
            return fail(ErrorCode::ParseError,
                        "mixed 2D and 3D vertices within one BLN object", where);
        }

        BlnObject object;
        object.name = header->name;
        object.flag = header->flag;
        object.flag_present = header->flag_present;
        object.has_z = all_z && !raw_vertices.empty();

        std::vector<Point3D> pts;
        pts.reserve(raw_vertices.size());
        for (const VertexLine& v : raw_vertices) {
            pts.push_back(Point3D{v.x, v.y, v.has_z ? v.z : 0.0});
        }

        if (pts.size() == 1) {
            object.type = BlnGeometryType::Point;
            object.vertices = std::move(pts);
        } else if (pts.size() > 1 && same_xy(pts.front(), pts.back())) {
            object.type = BlnGeometryType::Polygon;
            split_polygon_rings(pts, object);
        } else {
            object.type = BlnGeometryType::Polyline;
            object.vertices = std::move(pts);
        }

        file.objects.push_back(std::move(object));
    }

    return file;
} GS_IO_CATCH_ALLOC("parse_bln")

// --- write_bln ------------------------------------------------------------------

Result<std::string> write_bln(const BlnFile& file) {
    std::string out;

    for (std::size_t idx = 0; idx < file.objects.size(); ++idx) {
        const BlnObject& object = file.objects[idx];
        const std::string where = "object " + std::to_string(idx);

        if (object.flag != 0 && object.flag != 1) {
            return fail(ErrorCode::InvalidArgument,
                        "BLN blanking flag must be 0 or 1",
                        where + ": flag=" + std::to_string(object.flag));
        }

        // Collect the flat vertex sequence that will be written.
        std::vector<Point3D> rows;
        rows.reserve(object.vertices.size());
        for (const Point3D& p : object.vertices) {
            rows.push_back(p);
        }

        BlnGeometryType type = object.type;
        if (type == BlnGeometryType::Polygon) {
            if (rows.size() < 2) {
                return fail(ErrorCode::InvalidArgument,
                            "polygon requires at least 2 vertices", where);
            }
            if (!same_xy(rows.front(), rows.back())) {
                return fail(ErrorCode::InvalidArgument,
                            "polygon ring is not closed (first vertex != last vertex)",
                            where);
            }
            for (const auto& ring : object.inner_rings) {
                if (ring.size() < 2) {
                    return fail(ErrorCode::InvalidArgument,
                                "island ring requires at least 2 vertices", where);
                }
                // Each sub-ring is written as its closed loop, followed by the
                // outer ring's start vertex (Surfer complex-polygon convention).
                for (const Point3D& p : ring) rows.push_back(p);
                if (!same_xy(ring.front(), ring.back())) {
                    rows.push_back(ring.front());
                }
                rows.push_back(object.vertices.front());
            }
        } else if (type == BlnGeometryType::Point) {
            if (rows.size() != 1) {
                return fail(ErrorCode::InvalidArgument,
                            "point object must hold exactly 1 vertex",
                            where + ": got " + std::to_string(rows.size()));
            }
        } else {  // Polyline
            if (rows.size() < 2) {
                return fail(ErrorCode::InvalidArgument,
                            "polyline requires at least 2 vertices", where);
            }
            if (same_xy(rows.front(), rows.back())) {
                return fail(ErrorCode::InvalidArgument,
                            "polyline first vertex equals last vertex (would parse as polygon)",
                            where);
            }
        }

        // Determine whether Z is written: per-object has_z, or any vertex that
        // carries a non-default Z when has_z is set. Respect has_z strictly so
        // a 2D object writes 2D rows even if a stray z is present.
        const bool write_z = object.has_z;

        // Header: '<count>,<flag>' plus optional ' "<name>"'.
        out += std::to_string(rows.size());
        out += ',';
        out += (object.flag == 1) ? '1' : '0';
        if (!object.name.empty()) {
            out += " \"";
            for (char c : object.name) {
                if (c == '"') out += "\"\"";
                else out += c;
            }
            out += '"';
        }
        out += '\n';

        for (const Point3D& p : rows) {
            out += format_double(p.x);
            out += ',';
            out += format_double(p.y);
            if (write_z) {
                out += ',';
                out += format_double(p.z);
            }
            out += '\n';
        }
    }

    return out;
}

// --- File I/O --------------------------------------------------------------------

Result<BlnFile> load_bln(const std::filesystem::path& path) try {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::FileNotFound,
                    "cannot open BLN file for reading",
                    path.string());
    }
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::ParseError, "I/O error while reading BLN file", path.string());
    }
    return parse_bln(text, path.string());
} GS_IO_CATCH_ALLOC("load_bln")

Result<void> save_bln(const BlnFile& file, const std::filesystem::path& path) {
    const Result<std::string> text = write_bln(file);
    if (!text) return gs::core::Unexpected<gs::core::Error>{text.error()};

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return gs::core::make_unexpected(ErrorCode::FileNotFound,
                                         "cannot open BLN file for writing",
                                         path.string());
    }
    out.write(text->data(), static_cast<std::streamsize>(text->size()));
    out.flush();
    if (!out) {
        return gs::core::make_unexpected(ErrorCode::ParseError,
                                         "I/O error while writing BLN file",
                                         path.string());
    }
    return gs::core::ok_result();
}

// --- to_fault_traces ---------------------------------------------------------------

Result<std::vector<gs::core::FaultTrace>> to_fault_traces(const BlnFile& file) {
    std::vector<gs::core::FaultTrace> traces;
    traces.reserve(file.objects.size());
    for (std::size_t i = 0; i < file.objects.size(); ++i) {
        const BlnObject& o = file.objects[i];
        const std::string where = "object " + std::to_string(i);
        if (o.type == BlnGeometryType::Point) {
            return fail(ErrorCode::InvalidArgument,
                        "point object cannot be converted to a fault trace", where);
        }
        if (!o.inner_rings.empty()) {
            return fail(ErrorCode::InvalidArgument,
                        "multi-ring polygon cannot be converted to a single fault trace",
                        where);
        }
        gs::core::FaultTrace trace;
        trace.closed = (o.type == BlnGeometryType::Polygon);
        trace.vertices.reserve(o.vertices.size());
        for (const Point3D& p : o.vertices) {
            trace.vertices.push_back(gs::core::Point2D{p.x, p.y});
        }
        traces.push_back(std::move(trace));
    }
    return traces;
}

}  // namespace gs::io
