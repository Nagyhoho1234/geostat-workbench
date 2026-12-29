// =============================================================================
//  gs_io/vector_codecs.cpp — GDAL/OGR & Native Vector/CAD Codecs (Task T-028)
// =============================================================================

#include "vector_codecs.hpp"
#include "gs_io_internal.hpp"

#ifndef GS_IO_HAS_GDAL
#define GS_IO_HAS_GDAL 0
#endif
#ifndef GS_IO_HAS_LIBZIP
#define GS_IO_HAS_LIBZIP 0
#endif

#if GS_IO_HAS_GDAL
#include <gdal.h>
#include <ogr_api.h>
#include <ogr_srs_api.h>
#include <cpl_conv.h>
#include <cpl_string.h>
#endif

#if GS_IO_HAS_LIBZIP
#include <zip.h>
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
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
#include <variant>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::io {

using gs::core::ErrorCode;
using gs::core::Result;

namespace {

void strip_closing_vertex(std::vector<VectorVertex>& ring);  // GW-ADAPT: used by the DXF reader (781b099)

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

#if GS_IO_HAS_GDAL
void ensure_ogr_registered() {
    static std::once_flag once;
    std::call_once(once, [] {
        GDALAllRegister();
        OGRRegisterAll();
    });
}
#endif

[[nodiscard]] std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

[[nodiscard]] std::string trim_copy(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

[[nodiscard]] bool parse_c_double(std::string_view s, double& out) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.empty()) return false;
    if (s.size() > 1 && s.front() == '+' &&
        ((s[1] >= '0' && s[1] <= '9') || s[1] == '.')) {
        s.remove_prefix(1);
    }
    double v = 0.0;
    const auto res = gs::core::from_chars(s.data(), s.data() + s.size(), v);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

[[nodiscard]] double parse_c_double_or_zero(std::string_view s) noexcept {
    double v = 0.0;
    return parse_c_double(s, v) ? v : 0.0;
}

// std::atoi replacement for DXF group codes / flags: leading blanks, optional
// sign, digits; trailing text is ignored. Unlike atoi, an out-of-range value
// has defined behaviour (0).
[[nodiscard]] int parse_c_int_or_zero(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    int v = 0;
    const auto res = gs::core::from_chars(s.data(), s.data() + s.size(), v);
    return res.ec == std::errc() ? v : 0;
}

[[nodiscard]] bool parse_c_xy_pair(std::string_view line, double& x, double& y) noexcept {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.remove_prefix(1);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
    if (line.empty()) return false;
    const std::size_t comma = line.find(',');
    if (comma != std::string_view::npos) {
        return parse_c_double(line.substr(0, comma), x) &&
               parse_c_double(line.substr(comma + 1), y);
    }
    std::size_t sp = 0;
    while (sp < line.size() && !std::isspace(static_cast<unsigned char>(line[sp]))) ++sp;
    if (sp >= line.size()) return false;
    return parse_c_double(line.substr(0, sp), x) && parse_c_double(line.substr(sp), y);
}

[[nodiscard]] Result<std::string> read_text_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        return gs::core::make_error(ErrorCode::FileNotFound, "cannot open vector file", path_to_utf8(p));
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

[[nodiscard]] Result<void> write_text_file(const std::filesystem::path& p, const std::string& data) {
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return gs::core::make_error(ErrorCode::FileNotFound, "cannot write vector file", path_to_utf8(p));
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
    if (!ofs.good()) {
        return gs::core::make_error(ErrorCode::ParseError, "failed writing vector file", path_to_utf8(p));
    }
    return {};
}

void write_optional_prj(const std::filesystem::path& path,
                        const std::optional<crs::SpatialReferenceSidecar>& crs,
                        bool enabled) {
    if (!enabled || !crs) return;
    auto prj = crs::serialize_prj(*crs);
    if (!prj) return;
    std::filesystem::path pp = path;
    pp.replace_extension(".prj");
    (void)write_text_file(pp, *prj);
}

void write_optional_gsr2(const std::filesystem::path& path,
                         const std::optional<crs::SpatialReferenceSidecar>& crs,
                         bool enabled) {
    if (!enabled || !crs) return;
    auto gsr = crs::serialize_gsr2_json(*crs);
    if (!gsr) return;
    std::filesystem::path gp = path;
    gp.replace_extension(".gsr2");
    (void)write_text_file(gp, *gsr);
}

std::optional<crs::SpatialReferenceSidecar> read_optional_prj(const std::filesystem::path& path) {
    std::filesystem::path gp = path;
    gp.replace_extension(".gsr2");
    if (std::filesystem::exists(gp)) {
        if (auto txt = read_text_file(gp)) {
            if (auto sc = crs::parse_gsr(*txt)) return *sc;
        }
    }
    std::filesystem::path pp = path;
    pp.replace_extension(".prj");
    if (!std::filesystem::exists(pp)) return std::nullopt;
    auto txt = read_text_file(pp);
    if (!txt) return std::nullopt;
    auto sc = crs::parse_prj(*txt);
    if (!sc) return std::nullopt;
    return *sc;
}

// --- XML escaping helpers (KML / KMZ) ----------------------------------------

[[nodiscard]] std::string xml_escape_vec(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

[[nodiscard]] std::string xml_unescape_vec(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const std::size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(s[i]);
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (!ent.empty() && ent.front() == '#') {
            unsigned long cp = 0;
            bool ok = false;
            if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
                ok = gs::core::from_chars(ent.data() + 2, ent.data() + ent.size(), cp, 16).ec == std::errc{};
            } else {
                ok = gs::core::from_chars(ent.data() + 1, ent.data() + ent.size(), cp, 10).ec == std::errc{};
            }
            if (ok && cp < 0x80) out.push_back(static_cast<char>(cp));
            else out.push_back('?');
        } else {
            out.push_back('&');
            continue;
        }
        i = semi;
    }
    return out;
}

// --- Native 64-bit DXF codec (POINT, LINE, LWPOLYLINE, 3D POLYLINE, CIRCLE,
//     ARC, ELLIPSE, TEXT, MTEXT, 3DFACE, bulge group 42, holes, XDATA) --------

constexpr double kPi = 3.14159265358979323846;

void write_dxf_xdata(std::ostringstream& os, const std::vector<VectorAttr>& attrs) {
    if (attrs.empty()) return;
    os << "1001\nGS_ATTR\n";
    for (const auto& a : attrs) {
        if (a.name == "DXF_ENTITY") continue;
        std::string safe_name = a.name;
        std::replace(safe_name.begin(), safe_name.end(), '\n', ' ');
        std::replace(safe_name.begin(), safe_name.end(), '\r', ' ');
        std::string payload;
        if (const auto* sv = std::get_if<std::string>(&a.value)) {
            std::string clean = *sv;
            std::replace(clean.begin(), clean.end(), '\n', ' ');
            std::replace(clean.begin(), clean.end(), '\r', ' ');
            payload = safe_name + "=s:" + clean;
        } else if (const auto* iv = std::get_if<int64_t>(&a.value)) {
            payload = safe_name + "=i:" + std::to_string(*iv);
        } else if (const auto* dv = std::get_if<double>(&a.value)) {
            std::ostringstream ds;
            ds.imbue(std::locale::classic());
            ds << std::setprecision(17) << *dv;
            payload = safe_name + "=d:" + ds.str();
        }
        os << "1000\n" << payload << "\n";
    }
}

void parse_dxf_xdata_entry(std::string_view payload, VectorFeature& f) {
    const std::size_t eq = payload.find('=');
    if (eq == std::string_view::npos || eq == 0) return;
    std::string key(payload.substr(0, eq));
    std::string_view rest = payload.substr(eq + 1);
    if (rest.size() >= 2 && rest[1] == ':') {
        const char tag = rest[0];
        const std::string_view val = rest.substr(2);
        if (tag == 'i') {
            int64_t iv = 0;
            const auto r = gs::core::from_chars(val.data(), val.data() + val.size(), iv);
            if (r.ec == std::errc{} && r.ptr == val.data() + val.size()) {
                f.set_attr(std::move(key), iv);
                return;
            }
        } else if (tag == 'd') {
            double dv = 0.0;
            if (parse_c_double(val, dv)) {
                f.set_attr(std::move(key), dv);
                return;
            }
        } else if (tag == 's') {
            f.set_attr(std::move(key), std::string(val));
            return;
        }
    }
    f.set_attr(std::move(key), std::string(rest));
}

void expand_dxf_bulges(std::vector<VectorVertex>& verts,
                       const std::vector<double>& bulges,
                       bool closed) {
    bool any_bulge = false;
    for (double b : bulges) {
        if (std::fabs(b) > 1e-9) { any_bulge = true; break; }
    }
    if (!any_bulge || verts.size() < 2) return;

    std::vector<VectorVertex> expanded;
    expanded.reserve(verts.size() * 4);
    const std::size_t n = verts.size();
    const std::size_t seg_count = closed ? n : (n - 1);
    for (std::size_t idx = 0; idx < seg_count; ++idx) {
        const VectorVertex& p0 = verts[idx];
        const VectorVertex& p1 = verts[(idx + 1) % n];
        expanded.push_back(p0);
        const double b = (idx < bulges.size()) ? bulges[idx] : 0.0;
        if (std::fabs(b) <= 1e-9) continue;

        const double dx = p1.x - p0.x;
        const double dy = p1.y - p0.y;
        const double chord = std::hypot(dx, dy);
        if (chord <= 1e-12) continue;

        const double theta = 4.0 * std::atan(b);
        const double radius = (0.5 * chord) * (1.0 + b * b) / (2.0 * std::fabs(b));
        const double apothem = (0.5 * chord) * (1.0 - b * b) / (2.0 * b);
        const double mx = 0.5 * (p0.x + p1.x);
        const double my = 0.5 * (p0.y + p1.y);
        const double cx = mx - (dy / chord) * apothem;
        const double cy = my + (dx / chord) * apothem;
        const double a0 = std::atan2(p0.y - cy, p0.x - cx);
        const int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(theta) / (kPi / 16.0))), 4, 64);
        for (int s = 1; s < steps; ++s) {
            const double t = static_cast<double>(s) / static_cast<double>(steps);
            const double ang = a0 + theta * t;
            expanded.push_back(VectorVertex{
                cx + radius * std::cos(ang),
                cy + radius * std::sin(ang),
                p0.z + (p1.z - p0.z) * t,
            });
        }
    }
    if (!closed) expanded.push_back(verts.back());
    verts = std::move(expanded);
}

void emit_dxf_ring(std::ostringstream& os,
                   const std::vector<VectorVertex>& verts,
                   const std::string& layer,
                   bool closed,
                   bool is3d,
                   bool use_lwpolyline,
                   const std::vector<VectorAttr>* xdata_attrs,
                   bool tag_as_hole) {
    bool constant_z = true;
    const double z0 = is3d ? verts[0].z : 0.0;
    for (const auto& v : verts) {
        if (is3d && std::fabs(v.z - z0) > 1e-12) {
            constant_z = false;
            break;
        }
    }
    if (use_lwpolyline && (!is3d || constant_z)) {
        os << "0\nLWPOLYLINE\n8\n" << layer << "\n90\n" << verts.size()
           << "\n70\n" << (closed ? 1 : 0) << "\n38\n" << z0 << "\n";
        for (const auto& v : verts) {
            os << "10\n" << v.x << "\n20\n" << v.y << "\n";
        }
        if (tag_as_hole) os << "1001\nGS_HOLE\n";
        if (xdata_attrs) write_dxf_xdata(os, *xdata_attrs);
    } else {
        const int flag = (is3d ? 8 : 0) | (closed ? 1 : 0);
        os << "0\nPOLYLINE\n8\n" << layer << "\n66\n1\n10\n0.0\n20\n0.0\n30\n0.0\n70\n"
           << flag << "\n";
        if (tag_as_hole) os << "1001\nGS_HOLE\n";
        if (xdata_attrs) write_dxf_xdata(os, *xdata_attrs);
        for (const auto& v : verts) {
            os << "0\nVERTEX\n8\n" << layer << "\n70\n" << (is3d ? 32 : 0)
               << "\n10\n" << v.x << "\n20\n" << v.y << "\n30\n" << (is3d ? v.z : 0.0) << "\n";
        }
        os << "0\nSEQEND\n8\n" << layer << "\n";
    }
}

Result<void> write_dxf_native(const std::filesystem::path& path,
                              const VectorDataset& ds,
                              const VectorWriteOptions& opts) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(17);
    os << "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n0\nENDSEC\n";
    os << "0\nSECTION\n2\nENTITIES\n";

    for (const auto& f : ds.features) {
        const std::string layer = f.layer.empty() ? std::string("0") : f.layer;
        const bool is3d = f.has_z || opts.force_3d;

        if (f.kind == VectorGeomKind::Point && !f.vertices.empty()) {
            const auto& v = f.vertices[0];
            const auto etype = f.attr_string("DXF_ENTITY");
            const auto txt = f.attr_string("TEXT");
            if (etype && (*etype == "TEXT" || *etype == "MTEXT") && txt) {
                os << "0\nTEXT\n8\n" << layer << "\n10\n" << v.x << "\n20\n" << v.y
                   << "\n30\n" << (is3d ? v.z : 0.0)
                   << "\n40\n" << f.attr_double("TEXT_HEIGHT").value_or(1.0)
                   << "\n50\n" << f.attr_double("ROTATION").value_or(0.0)
                   << "\n1\n" << *txt << "\n";
                write_dxf_xdata(os, f.attributes);
            } else {
                os << "0\nPOINT\n8\n" << layer << "\n10\n" << v.x << "\n20\n" << v.y
                   << "\n30\n" << (is3d ? v.z : 0.0) << "\n";
                write_dxf_xdata(os, f.attributes);
            }
        } else if ((f.kind == VectorGeomKind::Polyline || f.kind == VectorGeomKind::Polygon) &&
                   f.vertices.size() >= 2) {
            const bool closed = (f.kind == VectorGeomKind::Polygon);
            emit_dxf_ring(os, f.vertices, layer, closed, is3d, opts.dxf_use_lwpolyline,
                          &f.attributes, false);
            if (closed) {
                for (const auto& hole : f.holes) {
                    if (hole.size() >= 3) {
                        emit_dxf_ring(os, hole, layer, true, is3d, opts.dxf_use_lwpolyline,
                                      nullptr, true);
                    }
                }
            }
        }
    }

    os << "0\nENDSEC\n0\nEOF\n";
    if (auto wr = write_text_file(path, os.str()); !wr) return wr.error();
    write_optional_prj(path, ds.crs, opts.write_prj_sidecar);
    write_optional_gsr2(path, ds.crs, opts.write_gsr2_sidecar);
    return {};
}

Result<VectorDataset> read_dxf_native(const std::filesystem::path& path) {
    auto txt = read_text_file(path);
    if (!txt) return txt.error();

    std::vector<std::pair<int, std::string>> pairs;
    std::istringstream iss(*txt);
    std::string lcode, lval;
    while (std::getline(iss, lcode) && std::getline(iss, lval)) {
        const std::string c = trim_copy(lcode);
        if (c.empty()) continue;
        const int gc = parse_c_int_or_zero(c);
        if (gc == 1 || gc == 3 || gc == 1000) {
            if (!lval.empty() && lval.back() == '\r') lval.pop_back();
            pairs.emplace_back(gc, std::move(lval));
        } else {
            pairs.emplace_back(gc, trim_copy(lval));
        }
    }

    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::Dxf;
    ds.crs = read_optional_prj(path);

    auto handle_xdata = [](int gc, const std::string& gv, bool& in_gs_attr, bool& in_gs_hole,
                           VectorFeature& f) -> bool {
        if (gc == 1001) {
            in_gs_attr = (gv == "GS_ATTR");
            if (gv == "GS_HOLE") in_gs_hole = true;
            return true;
        }
        if (gc == 1000 && in_gs_attr) {
            parse_dxf_xdata_entry(gv, f);
            return true;
        }
        return false;
    };

    bool in_entities = false;
    std::size_t i = 0;
    while (i < pairs.size()) {
        const int code = pairs[i].first;
        const std::string& val = pairs[i].second;
        if (code == 0 && val == "SECTION" && i + 1 < pairs.size() && pairs[i + 1].first == 2) {
            in_entities = (pairs[i + 1].second == "ENTITIES");
            i += 2;
            continue;
        }
        if (code == 0 && val == "ENDSEC") {
            in_entities = false;
            ++i;
            continue;
        }
        if (!in_entities || code != 0) {
            ++i;
            continue;
        }

        const std::string etype = val;
        ++i;
        bool in_gs_attr = false;
        bool in_gs_hole = false;

        if (etype == "POINT") {
            VectorFeature f;
            f.kind = VectorGeomKind::Point;
            VectorVertex v{};
            bool saw_z = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) v.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) v.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { v.z = parse_c_double_or_zero(gv); saw_z = true; }
                }
                ++i;
            }
            f.has_z = saw_z;
            f.vertices.push_back(v);
            ds.features.push_back(std::move(f));
        } else if (etype == "LINE") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polyline;
            VectorVertex a{}, b{};
            bool saw_z = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) a.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) a.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { a.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 11) b.x = parse_c_double_or_zero(gv);
                    else if (gc == 21) b.y = parse_c_double_or_zero(gv);
                    else if (gc == 31) { b.z = parse_c_double_or_zero(gv); saw_z = true; }
                }
                ++i;
            }
            f.has_z = saw_z;
            f.vertices = {a, b};
            ds.features.push_back(std::move(f));
        } else if (etype == "LWPOLYLINE") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polyline;
            double elev = 0.0;
            bool has_elev = false;
            int flags = 0;
            VectorVertex cur{};
            double cur_bulge = 0.0;
            bool have_x = false;
            std::vector<double> bulges;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 70) flags = parse_c_int_or_zero(gv);
                    else if (gc == 38) { elev = parse_c_double_or_zero(gv); has_elev = true; }
                    else if (gc == 10) {
                        if (have_x) {
                            f.vertices.push_back(cur);
                            bulges.push_back(cur_bulge);
                        }
                        cur = VectorVertex{parse_c_double_or_zero(gv), 0.0, 0.0};
                        cur_bulge = 0.0;
                        have_x = true;
                    } else if (gc == 20) {
                        cur.y = parse_c_double_or_zero(gv);
                    } else if (gc == 42) {
                        cur_bulge = parse_c_double_or_zero(gv);
                    }
                }
                ++i;
            }
            if (have_x) {
                f.vertices.push_back(cur);
                bulges.push_back(cur_bulge);
            }
            if (has_elev) {
                f.has_z = true;
                for (auto& v : f.vertices) v.z = elev;
                f.set_attr("ZLEVEL", elev);
            }
            const bool is_closed = ((flags & 1) != 0);
            expand_dxf_bulges(f.vertices, bulges, is_closed);
            // GW-ADAPT: bug fix ported from Gridding Studio 781b099 (qa/surfer-bf).
            // A closed polyline may repeat its first vertex at the end (Surfer's
            // ExportContours does); rings are stored open, so drop the repeat.
            if (is_closed) strip_closing_vertex(f.vertices);
            if (is_closed && f.vertices.size() >= 3) f.kind = VectorGeomKind::Polygon;
            if (in_gs_hole && f.vertices.size() >= 3 && !ds.features.empty() &&
                ds.features.back().kind == VectorGeomKind::Polygon) {
                ds.features.back().holes.push_back(std::move(f.vertices));
            } else if (f.vertices.size() >= 2) {
                ds.features.push_back(std::move(f));
            }
        } else if (etype == "POLYLINE") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polyline;
            int flags = 0;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 70) flags = parse_c_int_or_zero(gv);
                }
                ++i;
            }
            bool saw_z = (flags & 8) != 0;
            std::vector<double> bulges;
            while (i < pairs.size()) {
                if (pairs[i].first == 0 && pairs[i].second == "SEQEND") {
                    ++i;
                    while (i < pairs.size() && pairs[i].first != 0) ++i;
                    break;
                }
                if (pairs[i].first == 0 && pairs[i].second == "VERTEX") {
                    ++i;
                    VectorVertex v{};
                    double vb = 0.0;
                    while (i < pairs.size() && pairs[i].first != 0) {
                        const int gc = pairs[i].first;
                        const std::string& gv = pairs[i].second;
                        if (gc == 10) v.x = parse_c_double_or_zero(gv);
                        else if (gc == 20) v.y = parse_c_double_or_zero(gv);
                        else if (gc == 30) { v.z = parse_c_double_or_zero(gv); saw_z = true; }
                        else if (gc == 42) vb = parse_c_double_or_zero(gv);
                        ++i;
                    }
                    f.vertices.push_back(v);
                    bulges.push_back(vb);
                } else {
                    break;
                }
            }
            f.has_z = saw_z;
            const bool is_closed = ((flags & 1) != 0);
            expand_dxf_bulges(f.vertices, bulges, is_closed);
            // GW-ADAPT: bug fix ported from Gridding Studio 781b099 (qa/surfer-bf).
            // A closed polyline may repeat its first vertex at the end (Surfer's
            // ExportContours does); rings are stored open, so drop the repeat.
            if (is_closed) strip_closing_vertex(f.vertices);
            if (is_closed && f.vertices.size() >= 3) f.kind = VectorGeomKind::Polygon;
            if (in_gs_hole && f.vertices.size() >= 3 && !ds.features.empty() &&
                ds.features.back().kind == VectorGeomKind::Polygon) {
                ds.features.back().holes.push_back(std::move(f.vertices));
            } else if (f.vertices.size() >= 2) {
                ds.features.push_back(std::move(f));
            }
        } else if (etype == "CIRCLE") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polygon;
            VectorVertex c{};
            double radius = 0.0;
            bool saw_z = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) c.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) c.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { c.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 40) radius = parse_c_double_or_zero(gv);
                }
                ++i;
            }
            if (radius > 0.0) {
                f.has_z = saw_z;
                constexpr int kSegs = 64;
                f.vertices.reserve(kSegs);
                for (int s = 0; s < kSegs; ++s) {
                    const double ang = 2.0 * kPi * static_cast<double>(s) / static_cast<double>(kSegs);
                    f.vertices.push_back(VectorVertex{
                        c.x + radius * std::cos(ang),
                        c.y + radius * std::sin(ang),
                        saw_z ? c.z : 0.0,
                    });
                }
                f.set_attr("DXF_ENTITY", std::string("CIRCLE"));
                f.set_attr("RADIUS", radius);
                f.set_attr("CENTER_X", c.x);
                f.set_attr("CENTER_Y", c.y);
                ds.features.push_back(std::move(f));
            }
        } else if (etype == "ARC") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polyline;
            VectorVertex c{};
            double radius = 0.0, a0_deg = 0.0, a1_deg = 360.0;
            bool saw_z = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) c.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) c.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { c.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 40) radius = parse_c_double_or_zero(gv);
                    else if (gc == 50) a0_deg = parse_c_double_or_zero(gv);
                    else if (gc == 51) a1_deg = parse_c_double_or_zero(gv);
                }
                ++i;
            }
            if (radius > 0.0) {
                double sweep = a1_deg - a0_deg;
                while (sweep <= 0.0) sweep += 360.0;
                const int steps = std::clamp(static_cast<int>(std::ceil(sweep / 5.625)), 4, 64);
                f.has_z = saw_z;
                f.vertices.reserve(static_cast<std::size_t>(steps) + 1);
                for (int s = 0; s <= steps; ++s) {
                    const double ang = (a0_deg + sweep * static_cast<double>(s) / static_cast<double>(steps)) * kPi / 180.0;
                    f.vertices.push_back(VectorVertex{
                        c.x + radius * std::cos(ang),
                        c.y + radius * std::sin(ang),
                        saw_z ? c.z : 0.0,
                    });
                }
                f.set_attr("DXF_ENTITY", std::string("ARC"));
                f.set_attr("RADIUS", radius);
                ds.features.push_back(std::move(f));
            }
        } else if (etype == "ELLIPSE") {
            VectorFeature f;
            VectorVertex c{}, maj{1.0, 0.0, 0.0};
            double ratio = 1.0, t0 = 0.0, t1 = 2.0 * kPi;
            bool saw_z = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) c.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) c.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { c.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 11) maj.x = parse_c_double_or_zero(gv);
                    else if (gc == 21) maj.y = parse_c_double_or_zero(gv);
                    else if (gc == 31) { maj.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 40) ratio = parse_c_double_or_zero(gv);
                    else if (gc == 41) t0 = parse_c_double_or_zero(gv);
                    else if (gc == 42) t1 = parse_c_double_or_zero(gv);
                }
                ++i;
            }
            const double maj_len = std::hypot(maj.x, maj.y);
            if (maj_len > 1e-12 && ratio > 0.0) {
                // Minor axis vector perpendicular to major axis in XY plane
                const double min_x = -maj.y * ratio;
                const double min_y =  maj.x * ratio;
                double sweep = t1 - t0;
                while (sweep <= 0.0) sweep += 2.0 * kPi;
                const bool full = (std::fabs(sweep - 2.0 * kPi) < 1e-4);
                const int steps = full ? 64 : std::clamp(static_cast<int>(std::ceil(sweep / (kPi / 32.0))), 4, 64);
                f.kind = full ? VectorGeomKind::Polygon : VectorGeomKind::Polyline;
                f.has_z = saw_z;
                const int count = full ? steps : (steps + 1);
                f.vertices.reserve(static_cast<std::size_t>(count));
                for (int s = 0; s < count; ++s) {
                    const double ang = t0 + sweep * static_cast<double>(s) / static_cast<double>(steps);
                    const double ca = std::cos(ang);
                    const double sa = std::sin(ang);
                    f.vertices.push_back(VectorVertex{
                        c.x + maj.x * ca + min_x * sa,
                        c.y + maj.y * ca + min_y * sa,
                        saw_z ? (c.z + maj.z * ca) : 0.0,
                    });
                }
                f.set_attr("DXF_ENTITY", std::string("ELLIPSE"));
                ds.features.push_back(std::move(f));
            }
        } else if (etype == "TEXT" || etype == "MTEXT") {
            VectorFeature f;
            f.kind = VectorGeomKind::Point;
            VectorVertex p{};
            std::string text_chunks;
            std::string text_tail;
            double height = 0.0, rot = 0.0;
            bool saw_z = false, has_h = false, has_rot = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) p.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) p.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) { p.z = parse_c_double_or_zero(gv); saw_z = true; }
                    else if (gc == 3) text_chunks += gv;
                    else if (gc == 1) text_tail = gv;
                    else if (gc == 40) { height = parse_c_double_or_zero(gv); has_h = true; }
                    else if (gc == 50) { rot = parse_c_double_or_zero(gv); has_rot = true; }
                }
                ++i;
            }
            const std::string full_text = text_chunks + text_tail;
            f.has_z = saw_z;
            f.vertices.push_back(p);
            if (f.id.empty()) f.id = full_text;
            f.set_attr("DXF_ENTITY", etype);
            f.set_attr("TEXT", full_text);
            if (has_h) f.set_attr("TEXT_HEIGHT", height);
            if (has_rot) f.set_attr("ROTATION", rot);
            ds.features.push_back(std::move(f));
        } else if (etype == "3DFACE") {
            VectorFeature f;
            f.kind = VectorGeomKind::Polygon;
            f.has_z = true;
            VectorVertex c0{}, c1{}, c2{}, c3{};
            bool has_c3 = false;
            while (i < pairs.size() && pairs[i].first != 0) {
                const int gc = pairs[i].first;
                const std::string& gv = pairs[i].second;
                if (!handle_xdata(gc, gv, in_gs_attr, in_gs_hole, f)) {
                    if (gc == 8) f.layer = gv;
                    else if (gc == 10) c0.x = parse_c_double_or_zero(gv);
                    else if (gc == 20) c0.y = parse_c_double_or_zero(gv);
                    else if (gc == 30) c0.z = parse_c_double_or_zero(gv);
                    else if (gc == 11) c1.x = parse_c_double_or_zero(gv);
                    else if (gc == 21) c1.y = parse_c_double_or_zero(gv);
                    else if (gc == 31) c1.z = parse_c_double_or_zero(gv);
                    else if (gc == 12) c2.x = parse_c_double_or_zero(gv);
                    else if (gc == 22) c2.y = parse_c_double_or_zero(gv);
                    else if (gc == 32) c2.z = parse_c_double_or_zero(gv);
                    else if (gc == 13) { c3.x = parse_c_double_or_zero(gv); has_c3 = true; }
                    else if (gc == 23) { c3.y = parse_c_double_or_zero(gv); has_c3 = true; }
                    else if (gc == 33) { c3.z = parse_c_double_or_zero(gv); has_c3 = true; }
                }
                ++i;
            }
            f.vertices = {c0, c1, c2};
            if (has_c3) {
                const double d32 = std::hypot(c3.x - c2.x, c3.y - c2.y) + std::fabs(c3.z - c2.z);
                if (d32 > 1e-12) f.vertices.push_back(c3);
            }
            f.set_attr("DXF_ENTITY", std::string("3DFACE"));
            ds.features.push_back(std::move(f));
        }
    }
    return ds;
}

// --- Native Atlas BNA (.bna) codec ------------------------------------------

Result<void> write_bna(const std::filesystem::path& path, const VectorDataset& ds) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15);
    for (std::size_t idx = 0; idx < ds.features.size(); ++idx) {
        const auto& f = ds.features[idx];
        const std::string pid = f.id.empty() ? ("F" + std::to_string(idx + 1)) : f.id;
        if (f.kind == VectorGeomKind::Point && !f.vertices.empty()) {
            os << "\"" << pid << "\",\"" << f.layer << "\",1\n"
               << f.vertices[0].x << "," << f.vertices[0].y << "\n";
        } else if (f.kind == VectorGeomKind::Polyline && f.vertices.size() >= 2) {
            os << "\"" << pid << "\",\"" << f.layer << "\"," << -static_cast<int64_t>(f.vertices.size()) << "\n";
            for (const auto& v : f.vertices) os << v.x << "," << v.y << "\n";
        } else if (f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 3) {
            os << "\"" << pid << "\",\"" << f.layer << "\"," << (f.vertices.size() + 1) << "\n";
            for (const auto& v : f.vertices) os << v.x << "," << v.y << "\n";
            os << f.vertices.front().x << "," << f.vertices.front().y << "\n";
        }
    }
    return write_text_file(path, os.str());
}

Result<VectorDataset> read_bna(const std::filesystem::path& path) {
    auto txt = read_text_file(path);
    if (!txt) return txt.error();
    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::Bna;
    std::istringstream iss(*txt);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim_copy(line);
        if (line.empty()) continue;
        // Header: "ID1","ID2",count
        const std::size_t last_comma = line.rfind(',');
        if (last_comma == std::string::npos) continue;
        const int64_t cnt = std::strtoll(line.substr(last_comma + 1).c_str(), nullptr, 10);
        const std::size_t n = static_cast<std::size_t>(std::llabs(cnt));
        VectorFeature f;
        // Extract first quoted id
        const std::size_t q1 = line.find('"');
        const std::size_t q2 = (q1 != std::string::npos) ? line.find('"', q1 + 1) : std::string::npos;
        if (q1 != std::string::npos && q2 != std::string::npos) f.id = line.substr(q1 + 1, q2 - q1 - 1);
        f.kind = (cnt == 1) ? VectorGeomKind::Point
               : (cnt < 0)  ? VectorGeomKind::Polyline
                            : VectorGeomKind::Polygon;
        for (std::size_t k = 0; k < n && std::getline(iss, line); ++k) {
            double x = 0.0, y = 0.0;
            if (parse_c_xy_pair(line, x, y)) {
                f.vertices.push_back(VectorVertex{x, y, 0.0});
            }
        }
        if (f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 4) {
            const auto& a = f.vertices.front();
            const auto& b = f.vertices.back();
            if (std::hypot(a.x - b.x, a.y - b.y) < 1e-12) f.vertices.pop_back();
        }
        if (!f.vertices.empty()) ds.features.push_back(std::move(f));
    }
    return ds;
}

// --- Native Golden Software Boundary (.gsb) binary codec ---------------------
// Writes real Golden Software Boundary ("GSB\0") structured binary format with
// dataset/feature bounding boxes, shape types (1/3/5 2D, 11/13/15 3D), multi-part
// rings (polygon holes), and vertex arrays. Reader also accepts legacy "GSB2".

Result<void> write_gsb(const std::filesystem::path& path, const VectorDataset& ds) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return gs::core::make_error(ErrorCode::FileNotFound, "cannot write GSB", path_to_utf8(path));

    auto write_pod = [&](const auto& v) {
        ofs.write(reinterpret_cast<const char*>(&v), sizeof(v));
    };

    double ds_bbox[4] = {0.0, 0.0, 0.0, 0.0};
    bool has_ds_pts = false;
    auto expand_bbox = [](double bb[4], bool& init, const VectorVertex& v) {
        if (!init) {
            bb[0] = bb[2] = v.x;
            bb[1] = bb[3] = v.y;
            init = true;
        } else {
            bb[0] = std::min(bb[0], v.x);
            bb[1] = std::min(bb[1], v.y);
            bb[2] = std::max(bb[2], v.x);
            bb[3] = std::max(bb[3], v.y);
        }
    };
    for (const auto& f : ds.features) {
        for (const auto& v : f.vertices) expand_bbox(ds_bbox, has_ds_pts, v);
        for (const auto& h : f.holes) {
            for (const auto& v : h) expand_bbox(ds_bbox, has_ds_pts, v);
        }
    }

    const char magic[4] = {'G', 'S', 'B', '\0'};
    const uint32_t version = 1u;
    const uint32_t count = static_cast<uint32_t>(ds.features.size());
    ofs.write(magic, 4);
    write_pod(version);
    write_pod(count);
    ofs.write(reinterpret_cast<const char*>(ds_bbox), sizeof(ds_bbox));

    for (const auto& f : ds.features) {
        int32_t shape_type = 1;
        if (f.kind == VectorGeomKind::Point) shape_type = f.has_z ? 11 : 1;
        else if (f.kind == VectorGeomKind::Polyline) shape_type = f.has_z ? 13 : 3;
        else shape_type = f.has_z ? 15 : 5;

        double f_bbox[4] = {0.0, 0.0, 0.0, 0.0};
        bool has_f_pts = false;
        double zmin = 0.0, zmax = 0.0;
        bool has_z_mm = false;
        std::vector<uint32_t> part_starts;
        std::vector<VectorVertex> all_verts;

        auto push_part = [&](const std::vector<VectorVertex>& ring) {
            part_starts.push_back(static_cast<uint32_t>(all_verts.size()));
            for (const auto& v : ring) {
                expand_bbox(f_bbox, has_f_pts, v);
                if (f.has_z) {
                    if (!has_z_mm) { zmin = zmax = v.z; has_z_mm = true; }
                    else { zmin = std::min(zmin, v.z); zmax = std::max(zmax, v.z); }
                }
                all_verts.push_back(v);
            }
        };
        push_part(f.vertices);
        if (f.kind == VectorGeomKind::Polygon) {
            for (const auto& h : f.holes) {
                if (h.size() >= 3) push_part(h);
            }
        }

        const uint32_t idlen = static_cast<uint32_t>(f.id.size());
        const uint32_t layerlen = static_cast<uint32_t>(f.layer.size());
        const uint32_t num_parts = static_cast<uint32_t>(part_starts.size());
        const uint32_t num_points = static_cast<uint32_t>(all_verts.size());

        write_pod(shape_type);
        ofs.write(reinterpret_cast<const char*>(f_bbox), sizeof(f_bbox));
        write_pod(idlen);
        if (idlen > 0) ofs.write(f.id.data(), idlen);
        write_pod(layerlen);
        if (layerlen > 0) ofs.write(f.layer.data(), layerlen);
        write_pod(num_parts);
        write_pod(num_points);
        for (uint32_t ps : part_starts) write_pod(ps);
        for (const auto& v : all_verts) {
            write_pod(v.x);
            write_pod(v.y);
        }
        if (f.has_z) {
            write_pod(zmin);
            write_pod(zmax);
            for (const auto& v : all_verts) write_pod(v.z);
        }
    }
    ofs.flush();
    if (!ofs.good()) return gs::core::make_error(ErrorCode::ParseError, "failed writing GSB", path_to_utf8(path));
    return {};
}

Result<VectorDataset> read_gsb(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return gs::core::make_error(ErrorCode::FileNotFound, "cannot read GSB", path_to_utf8(path));
    char magic[4]{};
    ifs.read(magic, 4);
    if (!ifs) return gs::core::make_error(ErrorCode::ParseError, "invalid GSB header");

    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::Gsb;

    // File size, measured once: the per-feature plausibility checks below only
    // need the read position after that (see detail::StreamSizeProbe).
    const detail::StreamSizeProbe file_size(ifs);

    // Legacy "GSB2" backward-compatibility reader
    if (std::memcmp(magic, "GSB2", 4) == 0) {
        uint32_t count = 0;
        ifs.read(reinterpret_cast<char*>(&count), 4);
        if (!ifs) return gs::core::make_error(ErrorCode::ParseError, "invalid GSB2 header");
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t kind = 0, hz = 0;
            uint32_t idlen = 0, nv = 0;
            ifs.read(reinterpret_cast<char*>(&kind), 1);
            ifs.read(reinterpret_cast<char*>(&hz), 1);
            ifs.read(reinterpret_cast<char*>(&idlen), 4);
            if (!ifs || !detail::plausible_count(idlen, 1, file_size.remaining(ifs))) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB2 file");
            }
            VectorFeature f;
            f.kind = static_cast<VectorGeomKind>(kind);
            f.has_z = (hz != 0);
            f.id.resize(idlen);
            if (idlen > 0) ifs.read(f.id.data(), idlen);
            ifs.read(reinterpret_cast<char*>(&nv), 4);
            if (!ifs || !detail::plausible_count(nv, hz ? 24u : 16u, file_size.remaining(ifs))) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB2 file");
            }
            f.vertices.resize(nv);
            for (uint32_t k = 0; k < nv; ++k) {
                ifs.read(reinterpret_cast<char*>(&f.vertices[k].x), 8);
                ifs.read(reinterpret_cast<char*>(&f.vertices[k].y), 8);
                if (hz) ifs.read(reinterpret_cast<char*>(&f.vertices[k].z), 8);
            }
            if (!ifs) return gs::core::make_error(ErrorCode::ParseError, "truncated GSB2 file");
            ds.features.push_back(std::move(f));
        }
        return ds;
    }

    // Real Golden Software Boundary ("GSB\0") structured binary reader
    if (std::memcmp(magic, "GSB", 3) != 0) {
        return gs::core::make_error(ErrorCode::ParseError, "invalid GSB header");
    }
    auto read_pod = [&](auto& v) -> bool {
        ifs.read(reinterpret_cast<char*>(&v), sizeof(v));
        return static_cast<bool>(ifs);
    };
    uint32_t version = 0, count = 0;
    double ds_bbox[4]{};
    if (!read_pod(version) || !read_pod(count) ||
        !ifs.read(reinterpret_cast<char*>(ds_bbox), sizeof(ds_bbox))) {
        return gs::core::make_error(ErrorCode::ParseError, "truncated GSB file header");
    }
    (void)version;

    for (uint32_t i = 0; i < count; ++i) {
        int32_t shape_type = 0;
        double f_bbox[4]{};
        uint32_t idlen = 0, layerlen = 0, num_parts = 0, num_points = 0;
        if (!read_pod(shape_type) ||
            !ifs.read(reinterpret_cast<char*>(f_bbox), sizeof(f_bbox)) ||
            !read_pod(idlen)) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature record");
        }
        VectorFeature f;
        switch (shape_type) {
            case 1:  f.kind = VectorGeomKind::Point;    f.has_z = false; break;
            case 3:  f.kind = VectorGeomKind::Polyline; f.has_z = false; break;
            case 5:  f.kind = VectorGeomKind::Polygon;  f.has_z = false; break;
            case 11: f.kind = VectorGeomKind::Point;    f.has_z = true;  break;
            case 13: f.kind = VectorGeomKind::Polyline; f.has_z = true;  break;
            case 15: f.kind = VectorGeomKind::Polygon;  f.has_z = true;  break;
            default: f.kind = VectorGeomKind::Polyline; f.has_z = false; break;
        }
        if (!detail::plausible_count(idlen, 1, file_size.remaining(ifs))) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature id");
        }
        f.id.resize(idlen);
        if (idlen > 0 && !ifs.read(f.id.data(), idlen)) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature id");
        }
        if (!read_pod(layerlen)) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature layer");
        }
        if (!detail::plausible_count(layerlen, 1, file_size.remaining(ifs))) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature layer");
        }
        f.layer.resize(layerlen);
        if (layerlen > 0 && !ifs.read(f.layer.data(), layerlen)) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB feature layer");
        }
        if (!read_pod(num_parts) || !read_pod(num_points)) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated GSB part/point counts");
        }
        // Counts come from the file: each part start takes 4 bytes and each
        // vertex at least 16 (XY), so reject counts the file cannot hold.
        {
            const std::uint64_t remaining = file_size.remaining(ifs);
            if (!detail::plausible_count(num_parts, 4, remaining) ||
                !detail::plausible_count(num_points, 16, remaining)) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB part/point counts");
            }
        }
        std::vector<uint32_t> part_starts(num_parts);
        for (uint32_t p = 0; p < num_parts; ++p) {
            if (!read_pod(part_starts[p])) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB part table");
            }
        }
        std::vector<VectorVertex> all_verts(num_points);
        for (uint32_t k = 0; k < num_points; ++k) {
            if (!read_pod(all_verts[k].x) || !read_pod(all_verts[k].y)) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB XY vertices");
            }
        }
        if (f.has_z) {
            double zmin = 0.0, zmax = 0.0;
            if (!read_pod(zmin) || !read_pod(zmax)) {
                return gs::core::make_error(ErrorCode::ParseError, "truncated GSB Z range");
            }
            for (uint32_t k = 0; k < num_points; ++k) {
                if (!read_pod(all_verts[k].z)) {
                    return gs::core::make_error(ErrorCode::ParseError, "truncated GSB Z vertices");
                }
            }
        }

        if (num_parts <= 1) {
            f.vertices = std::move(all_verts);
        } else {
            for (uint32_t p = 0; p < num_parts; ++p) {
                const uint32_t beg = part_starts[p];
                const uint32_t end = (p + 1 < num_parts) ? part_starts[p + 1] : num_points;
                if (beg >= end || end > num_points) continue;
                std::vector<VectorVertex> ring(all_verts.begin() + beg, all_verts.begin() + end);
                if (p == 0) f.vertices = std::move(ring);
                else f.holes.push_back(std::move(ring));
            }
        }
        ds.features.push_back(std::move(f));
    }
    return ds;
}

// --- Native SEG-P1 seismic navigation codec ----------------------------------

Result<void> write_segp1(const std::filesystem::path& path, const VectorDataset& ds) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "H0100 SEG-P1 Gridding Studio Export\n";
    os << std::fixed << std::setprecision(3);
    int sp = 1;
    for (const auto& f : ds.features) {
        std::string line_name = f.layer.empty() ? std::string("LINE1") : f.layer;
        if (line_name.size() > 12) line_name.resize(12);
        for (const auto& v : f.vertices) {
            os << std::left << std::setw(12) << line_name << ' '
               << std::right << std::setw(6) << sp++ << ' '
               << std::setw(12) << v.x << ' '
               << std::setw(12) << v.y << ' '
               << std::setw(10) << (f.has_z ? v.z : 0.0) << '\n';
        }
    }
    return write_text_file(path, os.str());
}

Result<VectorDataset> read_segp1(const std::filesystem::path& path) {
    auto txt = read_text_file(path);
    if (!txt) return txt.error();
    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::SegP1;
    std::istringstream iss(*txt);
    iss.imbue(std::locale::classic());
    std::string line;
    while (std::getline(iss, line)) {
        line = trim_copy(line);
        if (line.empty() || line[0] == 'H' || line[0] == 'h') continue;
        std::istringstream ls(line);
        ls.imbue(std::locale::classic());
        std::string lname;
        int sp = 0;
        double x = 0.0, y = 0.0, z = 0.0;
        if (ls >> lname >> sp >> x >> y) {
            VectorFeature f;
            f.kind = VectorGeomKind::Point;
            f.layer = lname;
            f.id = std::to_string(sp);
            f.has_z = static_cast<bool>(ls >> z);
            f.vertices.push_back(VectorVertex{x, y, z});
            f.set_attr("SHOTPOINT", static_cast<int64_t>(sp));
            ds.features.push_back(std::move(f));
        }
    }
    return ds;
}

// --- Native Stanford PLY & Legacy VTK POLYDATA codecs ------------------------

enum class PlyScalarType : uint8_t {
    Int8, UInt8, Int16, UInt16, Int32, UInt32, Float32, Float64
};

[[nodiscard]] std::optional<PlyScalarType> parse_ply_type(std::string_view t) noexcept {
    if (t == "char" || t == "int8") return PlyScalarType::Int8;
    if (t == "uchar" || t == "uint8") return PlyScalarType::UInt8;
    if (t == "short" || t == "int16") return PlyScalarType::Int16;
    if (t == "ushort" || t == "uint16") return PlyScalarType::UInt16;
    if (t == "int" || t == "int32") return PlyScalarType::Int32;
    if (t == "uint" || t == "uint32") return PlyScalarType::UInt32;
    if (t == "float" || t == "float32") return PlyScalarType::Float32;
    if (t == "double" || t == "float64") return PlyScalarType::Float64;
    return std::nullopt;
}

[[nodiscard]] std::size_t ply_type_size(PlyScalarType t) noexcept {
    switch (t) {
        case PlyScalarType::Int8:
        case PlyScalarType::UInt8:   return 1;
        case PlyScalarType::Int16:
        case PlyScalarType::UInt16:  return 2;
        case PlyScalarType::Int32:
        case PlyScalarType::UInt32:
        case PlyScalarType::Float32: return 4;
        case PlyScalarType::Float64: return 8;
    }
    return 4;
}

[[nodiscard]] bool read_ply_scalar_bin(const uint8_t* data, std::size_t size, std::size_t& off,
                                       PlyScalarType t, bool big_endian, double& out) noexcept {
    const std::size_t n = ply_type_size(t);
    if (off + n > size) return false;
    uint8_t buf[8]{};
    if (big_endian) {
        for (std::size_t i = 0; i < n; ++i) buf[i] = data[off + (n - 1 - i)];
    } else {
        std::memcpy(buf, data + off, n);
    }
    off += n;
    switch (t) {
        case PlyScalarType::Int8:    { int8_t v = 0;   std::memcpy(&v, buf, 1); out = v; break; }
        case PlyScalarType::UInt8:   { uint8_t v = 0;  std::memcpy(&v, buf, 1); out = v; break; }
        case PlyScalarType::Int16:   { int16_t v = 0;  std::memcpy(&v, buf, 2); out = v; break; }
        case PlyScalarType::UInt16:  { uint16_t v = 0; std::memcpy(&v, buf, 2); out = v; break; }
        case PlyScalarType::Int32:   { int32_t v = 0;  std::memcpy(&v, buf, 4); out = v; break; }
        case PlyScalarType::UInt32:  { uint32_t v = 0; std::memcpy(&v, buf, 4); out = v; break; }
        case PlyScalarType::Float32: { float v = 0;    std::memcpy(&v, buf, 4); out = v; break; }
        case PlyScalarType::Float64: { double v = 0;   std::memcpy(&v, buf, 8); out = v; break; }
    }
    return true;
}

Result<void> write_ply(const std::filesystem::path& path, const VectorDataset& ds, bool binary = false) {
    std::vector<VectorVertex> verts;
    std::vector<std::vector<std::size_t>> faces;
    std::vector<std::string> extra_props;
    std::vector<std::vector<double>> extra_vals;

    // Collect numeric vertex attributes when writing point clouds
    bool all_points = !ds.features.empty();
    for (const auto& f : ds.features) {
        if (f.kind != VectorGeomKind::Point || f.vertices.size() != 1) {
            all_points = false;
            break;
        }
    }
    if (all_points) {
        for (const auto& a : ds.features[0].attributes) {
            if (std::holds_alternative<double>(a.value) || std::holds_alternative<int64_t>(a.value)) {
                if (a.name != "x" && a.name != "y" && a.name != "z") {
                    extra_props.push_back(a.name);
                }
            }
        }
    }

    for (const auto& f : ds.features) {
        const std::size_t base = verts.size();
        for (const auto& v : f.vertices) verts.push_back(v);
        if (all_points && !extra_props.empty()) {
            std::vector<double> row;
            row.reserve(extra_props.size());
            for (const auto& pn : extra_props) {
                row.push_back(f.attr_double(pn).value_or(0.0));
            }
            extra_vals.push_back(std::move(row));
        }
        if (f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 3) {
            std::vector<std::size_t> face;
            for (std::size_t k = 0; k < f.vertices.size(); ++k) face.push_back(base + k);
            faces.push_back(std::move(face));
        }
    }

    std::ostringstream hdr;
    hdr.imbue(std::locale::classic());
    hdr << "ply\nformat " << (binary ? "binary_little_endian 1.0" : "ascii 1.0") << "\n"
        << "element vertex " << verts.size() << "\n"
        << "property double x\nproperty double y\nproperty double z\n";
    for (const auto& pn : extra_props) {
        hdr << "property double " << pn << "\n";
    }
    hdr << "element face " << faces.size() << "\nproperty list uchar int vertex_indices\nend_header\n";

    if (!binary) {
        hdr << std::setprecision(15);
        for (std::size_t i = 0; i < verts.size(); ++i) {
            hdr << verts[i].x << " " << verts[i].y << " " << verts[i].z;
            if (i < extra_vals.size()) {
                for (double ev : extra_vals[i]) hdr << " " << ev;
            }
            hdr << "\n";
        }
        for (const auto& fc : faces) {
            hdr << fc.size();
            for (std::size_t idx : fc) hdr << " " << idx;
            hdr << "\n";
        }
        return write_text_file(path, hdr.str());
    }

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return gs::core::make_error(ErrorCode::FileNotFound, "cannot write binary PLY", path_to_utf8(path));
    const std::string hstr = hdr.str();
    ofs.write(hstr.data(), static_cast<std::streamsize>(hstr.size()));
    for (std::size_t i = 0; i < verts.size(); ++i) {
        ofs.write(reinterpret_cast<const char*>(&verts[i].x), 8);
        ofs.write(reinterpret_cast<const char*>(&verts[i].y), 8);
        ofs.write(reinterpret_cast<const char*>(&verts[i].z), 8);
        if (i < extra_vals.size()) {
            for (double ev : extra_vals[i]) {
                ofs.write(reinterpret_cast<const char*>(&ev), 8);
            }
        }
    }
    for (const auto& fc : faces) {
        const uint8_t cnt = static_cast<uint8_t>(std::min<std::size_t>(fc.size(), 255));
        ofs.write(reinterpret_cast<const char*>(&cnt), 1);
        for (std::size_t k = 0; k < cnt; ++k) {
            const int32_t idx = static_cast<int32_t>(fc[k]);
            ofs.write(reinterpret_cast<const char*>(&idx), 4);
        }
    }
    ofs.flush();
    if (!ofs.good()) return gs::core::make_error(ErrorCode::ParseError, "failed writing binary PLY", path_to_utf8(path));
    return {};
}

Result<VectorDataset> read_ply(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return gs::core::make_error(ErrorCode::FileNotFound, "cannot read PLY", path_to_utf8(path));
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());

    struct PlyProp {
        std::string name;
        bool is_list{false};
        PlyScalarType type{PlyScalarType::Float64};
        PlyScalarType count_type{PlyScalarType::UInt8};
        PlyScalarType item_type{PlyScalarType::Int32};
    };
    struct PlyElem {
        std::string name;
        std::size_t count{0};
        std::vector<PlyProp> props;
    };

    enum class PlyEncoding { Ascii, BinaryLE, BinaryBE };
    PlyEncoding enc = PlyEncoding::Ascii;
    std::vector<PlyElem> elems;

    // Parse header line by line directly over raw bytes to locate exact binary payload offset.
    std::size_t pos = 0;
    bool end_hdr = false;
    while (pos < raw.size()) {
        std::size_t nl = pos;
        while (nl < raw.size() && raw[nl] != '\n') ++nl;
        std::size_t line_end = nl;
        if (line_end > pos && raw[line_end - 1] == '\r') --line_end;
        const std::string line = trim_copy(std::string_view(
            reinterpret_cast<const char*>(raw.data() + pos), line_end - pos));
        pos = (nl < raw.size()) ? (nl + 1) : raw.size();

        if (line == "end_header") { end_hdr = true; break; }
        if (line.empty() || line.rfind("comment ", 0) == 0 || line == "ply") continue;

        std::istringstream ls(line);
        ls.imbue(std::locale::classic());
        std::string kw;
        ls >> kw;
        if (kw == "format") {
            std::string fmt_tok;
            ls >> fmt_tok;
            if (fmt_tok == "binary_little_endian") enc = PlyEncoding::BinaryLE;
            else if (fmt_tok == "binary_big_endian") enc = PlyEncoding::BinaryBE;
            else enc = PlyEncoding::Ascii;
        } else if (kw == "element") {
            PlyElem el;
            if (!(ls >> el.name >> el.count)) {
                return gs::core::make_error(ErrorCode::ParseError, "invalid PLY element line", line);
            }
            elems.push_back(std::move(el));
        } else if (kw == "property" && !elems.empty()) {
            std::string t1;
            ls >> t1;
            PlyProp prop;
            if (t1 == "list") {
                prop.is_list = true;
                std::string ct, it, pn;
                ls >> ct >> it >> pn;
                prop.count_type = parse_ply_type(ct).value_or(PlyScalarType::UInt8);
                prop.item_type = parse_ply_type(it).value_or(PlyScalarType::Int32);
                prop.name = std::move(pn);
            } else {
                std::string pn;
                ls >> pn;
                prop.type = parse_ply_type(t1).value_or(PlyScalarType::Float64);
                prop.name = std::move(pn);
            }
            elems.back().props.push_back(std::move(prop));
        }
    }
    if (!end_hdr) return gs::core::make_error(ErrorCode::ParseError, "invalid PLY header");

    // Element counts come from the header: validate them against the payload
    // before any resize()/loop, so a tiny file can neither request 2^64
    // vertices nor spin for 2^64 iterations.
    {
        const std::uint64_t payload = static_cast<std::uint64_t>(raw.size() - pos);
        for (const auto& el : elems) {
            if (el.count == 0) continue;
            std::uint64_t min_bytes = 0;
            for (const auto& pr : el.props) {
                if (enc == PlyEncoding::Ascii) min_bytes += 2;  // token + separator
                else min_bytes += ply_type_size(pr.is_list ? pr.count_type : pr.type);
            }
            if (min_bytes == 0) {
                if (el.name == "vertex") {
                    return gs::core::make_error(ErrorCode::ParseError, "PLY vertex element has no properties");
                }
                continue;  // property-less elements carry no payload; skipped below
            }
            if (!detail::plausible_count(el.count, min_bytes, payload + 1)) {
                return gs::core::make_error(ErrorCode::ParseError,
                                            "PLY element count exceeds the file size",
                                            el.name + ": " + std::to_string(el.count));
            }
        }
    }

    std::vector<VectorVertex> verts;
    std::vector<std::vector<VectorAttr>> vert_attrs;
    std::vector<std::vector<std::size_t>> faces;

    if (enc == PlyEncoding::Ascii) {
        std::string body(reinterpret_cast<const char*>(raw.data() + pos), raw.size() - pos);
        std::istringstream iss(body);
        iss.imbue(std::locale::classic());
        const auto truncated_ascii = [](const std::string& what) {
            return gs::core::make_error(ErrorCode::ParseError, "truncated or malformed ASCII PLY " + what);
        };
        for (const auto& el : elems) {
            if (el.props.empty()) continue;
            if (el.name == "vertex") {
                verts.resize(el.count);
                vert_attrs.resize(el.count);
                for (std::size_t i = 0; i < el.count; ++i) {
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            std::size_t k = 0;
                            iss >> k;
                            for (std::size_t j = 0; j < k && iss; ++j) { double dummy = 0.0; iss >> dummy; }
                        } else {
                            double v = 0.0;
                            iss >> v;
                            if (pr.name == "x") verts[i].x = v;
                            else if (pr.name == "y") verts[i].y = v;
                            else if (pr.name == "z") verts[i].z = v;
                            else vert_attrs[i].push_back(VectorAttr{pr.name, v});
                        }
                    }
                    if (!iss) return truncated_ascii("vertex data");
                }
            } else if (el.name == "face") {
                faces.reserve(el.count);
                for (std::size_t i = 0; i < el.count; ++i) {
                    std::vector<std::size_t> fidx;
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            std::size_t k = 0;
                            iss >> k;
                            const bool is_vi = (pr.name == "vertex_indices" || pr.name == "vertex_index");
                            for (std::size_t j = 0; j < k && iss; ++j) {
                                std::size_t idx = 0;
                                iss >> idx;
                                if (is_vi && iss) fidx.push_back(idx);
                            }
                        } else {
                            double dummy = 0.0;
                            iss >> dummy;
                        }
                    }
                    if (!iss) return truncated_ascii("face data");
                    if (!fidx.empty()) faces.push_back(std::move(fidx));
                }
            } else {
                // Skip unknown elements
                for (std::size_t i = 0; i < el.count; ++i) {
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            std::size_t k = 0; iss >> k;
                            for (std::size_t j = 0; j < k && iss; ++j) { double d = 0.0; iss >> d; }
                        } else {
                            double d = 0.0; iss >> d;
                        }
                    }
                    if (!iss) return truncated_ascii("element '" + el.name + "'");
                }
            }
        }
    } else {
        const bool be = (enc == PlyEncoding::BinaryBE);
        std::size_t off = pos;
        // A list length read from the file must be a non-negative count that
        // the remaining payload can back (every item takes >= 1 byte);
        // otherwise the double -> size_t cast would be UB / loop forever.
        const auto list_len = [&](double cnt_d, std::size_t& k) -> bool {
            if (!(cnt_d >= 0.0) || cnt_d > static_cast<double>(raw.size() - off)) return false;
            k = static_cast<std::size_t>(cnt_d);
            return true;
        };
        bool stop_all = false;  // truncated trailing unknown element: stop reading
        for (const auto& el : elems) {
            if (stop_all) break;
            if (el.props.empty()) continue;
            if (el.name == "vertex") {
                verts.resize(el.count);
                vert_attrs.resize(el.count);
                for (std::size_t i = 0; i < el.count; ++i) {
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            double cnt_d = 0.0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.count_type, be, cnt_d)) {
                                return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY vertex list");
                            }
                            std::size_t k = 0;
                            if (!list_len(cnt_d, k)) {
                                return gs::core::make_error(ErrorCode::ParseError, "invalid binary PLY vertex list length");
                            }
                            for (std::size_t j = 0; j < k; ++j) {
                                double dummy = 0.0;
                                if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.item_type, be, dummy)) {
                                    return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY");
                                }
                            }
                        } else {
                            double v = 0.0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.type, be, v)) {
                                return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY vertex");
                            }
                            if (pr.name == "x") verts[i].x = v;
                            else if (pr.name == "y") verts[i].y = v;
                            else if (pr.name == "z") verts[i].z = v;
                            else vert_attrs[i].push_back(VectorAttr{pr.name, v});
                        }
                    }
                }
            } else if (el.name == "face") {
                faces.reserve(el.count);
                for (std::size_t i = 0; i < el.count; ++i) {
                    std::vector<std::size_t> fidx;
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            double cnt_d = 0.0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.count_type, be, cnt_d)) {
                                return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY face");
                            }
                            std::size_t k = 0;
                            if (!list_len(cnt_d, k)) {
                                return gs::core::make_error(ErrorCode::ParseError, "invalid binary PLY face list length");
                            }
                            const bool is_vi = (pr.name == "vertex_indices" || pr.name == "vertex_index");
                            for (std::size_t j = 0; j < k; ++j) {
                                double iv = 0.0;
                                if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.item_type, be, iv)) {
                                    return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY face index");
                                }
                                // Range-checked before the cast (UB otherwise).
                                if (is_vi && iv >= 0.0 && iv < 18446744073709551616.0) {
                                    fidx.push_back(static_cast<std::size_t>(iv));
                                }
                            }
                        } else {
                            double dummy = 0.0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.type, be, dummy)) {
                                return gs::core::make_error(ErrorCode::ParseError, "truncated binary PLY face prop");
                            }
                        }
                    }
                    if (!fidx.empty()) faces.push_back(std::move(fidx));
                }
            } else {
                // Unknown element: skip its payload. A truncated trailing
                // unknown element stops parsing (previously only the inner
                // loop broke and the outer loop kept spinning el.count times).
                for (std::size_t i = 0; i < el.count && !stop_all; ++i) {
                    for (const auto& pr : el.props) {
                        if (pr.is_list) {
                            double cnt_d = 0.0;
                            std::size_t k = 0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.count_type, be, cnt_d) ||
                                !list_len(cnt_d, k)) {
                                stop_all = true;
                                break;
                            }
                            for (std::size_t j = 0; j < k; ++j) {
                                double d = 0.0;
                                if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.item_type, be, d)) {
                                    stop_all = true;
                                    break;
                                }
                            }
                            if (stop_all) break;
                        } else {
                            double d = 0.0;
                            if (!read_ply_scalar_bin(raw.data(), raw.size(), off, pr.type, be, d)) {
                                stop_all = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::Ply;
    if (faces.empty()) {
        for (std::size_t i = 0; i < verts.size(); ++i) {
            VectorFeature f;
            f.kind = VectorGeomKind::Point;
            f.has_z = true;
            f.vertices.push_back(verts[i]);
            if (i < vert_attrs.size()) f.attributes = std::move(vert_attrs[i]);
            ds.features.push_back(std::move(f));
        }
    } else {
        for (const auto& fidx : faces) {
            VectorFeature f;
            f.kind = VectorGeomKind::Polygon;
            f.has_z = true;
            for (std::size_t idx : fidx) {
                if (idx < verts.size()) f.vertices.push_back(verts[idx]);
            }
            if (f.vertices.size() >= 3) ds.features.push_back(std::move(f));
        }
    }
    return ds;
}

Result<void> write_vtk_polydata(const std::filesystem::path& path, const VectorDataset& ds) {
    std::vector<VectorVertex> verts;
    std::vector<std::vector<std::size_t>> lines;
    std::vector<std::vector<std::size_t>> polys;
    for (const auto& f : ds.features) {
        const std::size_t base = verts.size();
        for (const auto& v : f.vertices) verts.push_back(v);
        std::vector<std::size_t> idxs;
        for (std::size_t k = 0; k < f.vertices.size(); ++k) idxs.push_back(base + k);
        if (f.kind == VectorGeomKind::Polyline && idxs.size() >= 2) lines.push_back(std::move(idxs));
        else if (f.kind == VectorGeomKind::Polygon && idxs.size() >= 3) polys.push_back(std::move(idxs));
    }
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15);
    os << "# vtk DataFile Version 3.0\nGridding Studio Vector Export\nASCII\nDATASET POLYDATA\n";
    os << "POINTS " << verts.size() << " double\n";
    for (const auto& v : verts) os << v.x << " " << v.y << " " << v.z << "\n";
    if (!lines.empty()) {
        std::size_t total = 0;
        for (const auto& l : lines) total += l.size() + 1;
        os << "LINES " << lines.size() << " " << total << "\n";
        for (const auto& l : lines) {
            os << l.size();
            for (std::size_t idx : l) os << " " << idx;
            os << "\n";
        }
    }
    if (!polys.empty()) {
        std::size_t total = 0;
        for (const auto& p : polys) total += p.size() + 1;
        os << "POLYGONS " << polys.size() << " " << total << "\n";
        for (const auto& p : polys) {
            os << p.size();
            for (std::size_t idx : p) os << " " << idx;
            os << "\n";
        }
    }
    return write_text_file(path, os.str());
}

Result<VectorDataset> read_vtk_polydata(const std::filesystem::path& path) {
    auto txt = read_text_file(path);
    if (!txt) return txt.error();
    std::istringstream iss(*txt);
    iss.imbue(std::locale::classic());
    std::string tok;
    std::vector<VectorVertex> verts;
    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.format = VectorFormat::Vtk;
    bool had_cells = false;
    while (iss >> tok) {
        if (tok == "POINTS") {
            std::size_t n = 0;
            std::string dtype;
            iss >> n >> dtype;
            verts.resize(n);
            for (std::size_t i = 0; i < n; ++i) iss >> verts[i].x >> verts[i].y >> verts[i].z;
        } else if (tok == "LINES" || tok == "POLYGONS") {
            had_cells = true;
            std::size_t n = 0, total = 0;
            iss >> n >> total;
            for (std::size_t i = 0; i < n; ++i) {
                std::size_t k = 0;
                iss >> k;
                VectorFeature f;
                f.kind = (tok == "LINES") ? VectorGeomKind::Polyline : VectorGeomKind::Polygon;
                f.has_z = true;
                for (std::size_t j = 0; j < k; ++j) {
                    std::size_t idx = 0;
                    iss >> idx;
                    if (idx < verts.size()) f.vertices.push_back(verts[idx]);
                }
                if (!f.vertices.empty()) ds.features.push_back(std::move(f));
            }
        }
    }
    if (!had_cells) {
        for (const auto& v : verts) {
            VectorFeature f;
            f.kind = VectorGeomKind::Point;
            f.has_z = true;
            f.vertices.push_back(v);
            ds.features.push_back(std::move(f));
        }
    }
    return ds;
}

// --- Native KML / KMZ (via libzip) codec ------------------------------------

void parse_kml_coordinates(std::string_view coord_text,
                           std::vector<VectorVertex>& dst,
                           bool& has_z) {
    std::istringstream cs{std::string(coord_text)};
    cs.imbue(std::locale::classic());
    std::string tok;
    while (cs >> tok) {
        double x = 0.0, y = 0.0, z = 0.0;
        const std::string_view tv(tok);
        const std::size_t k1 = tv.find(',');
        if (k1 != std::string_view::npos) {
            const std::size_t k2 = tv.find(',', k1 + 1);
            const std::string_view sx = tv.substr(0, k1);
            const std::string_view sy =
                (k2 == std::string_view::npos) ? tv.substr(k1 + 1) : tv.substr(k1 + 1, k2 - k1 - 1);
            if (parse_c_double(sx, x) && parse_c_double(sy, y)) {
                if (k2 != std::string_view::npos && parse_c_double(tv.substr(k2 + 1), z)) {
                    has_z = true;
                }
                dst.push_back(VectorVertex{x, y, z});
            }
        }
    }
}

void strip_closing_vertex(std::vector<VectorVertex>& ring) {
    if (ring.size() >= 4) {
        const auto& a = ring.front();
        const auto& b = ring.back();
        if (std::hypot(a.x - b.x, a.y - b.y) < 1e-12) ring.pop_back();
    }
}

std::string serialize_kml_string(const VectorDataset& ds) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15);
    os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
       << "<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>\n"
       << "<name>" << xml_escape_vec(ds.name) << "</name>\n";
    for (const auto& f : ds.features) {
        os << "<Placemark><name>" << xml_escape_vec(f.id) << "</name>";
        if (!f.attributes.empty()) {
            os << "<ExtendedData>";
            for (const auto& a : f.attributes) {
                os << "<Data name=\"" << xml_escape_vec(a.name) << "\"><value>";
                if (const auto* sv = std::get_if<std::string>(&a.value)) {
                    os << xml_escape_vec(*sv);
                } else if (const auto* iv = std::get_if<int64_t>(&a.value)) {
                    os << *iv;
                } else if (const auto* dv = std::get_if<double>(&a.value)) {
                    os << *dv;
                }
                os << "</value></Data>";
            }
            os << "</ExtendedData>";
        }
        if (f.kind == VectorGeomKind::Point && !f.vertices.empty()) {
            const auto& v = f.vertices[0];
            os << "<Point><coordinates>" << v.x << "," << v.y << "," << (f.has_z ? v.z : 0.0)
               << "</coordinates></Point>";
        } else if (f.kind == VectorGeomKind::Polyline && f.vertices.size() >= 2) {
            os << "<LineString><coordinates>";
            for (std::size_t i = 0; i < f.vertices.size(); ++i) {
                if (i > 0) os << " ";
                os << f.vertices[i].x << "," << f.vertices[i].y << "," << (f.has_z ? f.vertices[i].z : 0.0);
            }
            os << "</coordinates></LineString>";
        } else if (f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 3) {
            auto write_ring = [&](const std::vector<VectorVertex>& ring) {
                os << "<LinearRing><coordinates>";
                for (const auto& v : ring) {
                    os << v.x << "," << v.y << "," << (f.has_z ? v.z : 0.0) << " ";
                }
                os << ring.front().x << "," << ring.front().y << ","
                   << (f.has_z ? ring.front().z : 0.0);
                os << "</coordinates></LinearRing>";
            };
            os << "<Polygon><outerBoundaryIs>";
            write_ring(f.vertices);
            os << "</outerBoundaryIs>";
            for (const auto& h : f.holes) {
                if (h.size() >= 3) {
                    os << "<innerBoundaryIs>";
                    write_ring(h);
                    os << "</innerBoundaryIs>";
                }
            }
            os << "</Polygon>";
        }
        os << "</Placemark>\n";
    }
    os << "</Document></kml>\n";
    return os.str();
}

void parse_kml_extended_data(std::string_view block, VectorFeature& proto) {
    const std::size_t e0 = block.find("<ExtendedData");
    if (e0 == std::string_view::npos) return;
    const std::size_t e1 = block.find("</ExtendedData>", e0);
    if (e1 == std::string_view::npos) return;
    const std::string_view ed = block.substr(e0, e1 - e0);

    auto store_val = [&](std::string key, std::string raw_val) {
        const std::string trimmed = trim_copy(raw_val);
        if (!trimmed.empty()) {
            // Try integer first (no decimal/exponent), then double, else string.
            bool looks_int = true;
            std::size_t start = (trimmed[0] == '-' || trimmed[0] == '+') ? 1 : 0;
            if (start >= trimmed.size()) looks_int = false;
            for (std::size_t k = start; k < trimmed.size() && looks_int; ++k) {
                if (trimmed[k] < '0' || trimmed[k] > '9') looks_int = false;
            }
            if (looks_int) {
                int64_t iv = 0;
                const auto r = gs::core::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), iv);
                if (r.ec == std::errc{} && r.ptr == trimmed.data() + trimmed.size()) {
                    proto.set_attr(std::move(key), iv);
                    return;
                }
            }
            double dv = 0.0;
            if (parse_c_double(trimmed, dv)) {
                proto.set_attr(std::move(key), dv);
                return;
            }
        }
        proto.set_attr(std::move(key), std::move(raw_val));
    };

    // <Data name="..."><value>...</value></Data>
    std::size_t p = 0;
    while (true) {
        const std::size_t d0 = ed.find("<Data", p);
        if (d0 == std::string_view::npos) break;
        const std::size_t d1 = ed.find("</Data>", d0);
        if (d1 == std::string_view::npos) break;
        const std::string_view dblk = ed.substr(d0, d1 - d0);
        p = d1 + 7;

        const std::size_t npos = dblk.find("name=");
        if (npos == std::string_view::npos || npos + 6 >= dblk.size()) continue;
        const char q = dblk[npos + 5];
        if (q != '"' && q != '\'') continue;
        const std::size_t nend = dblk.find(q, npos + 6);
        if (nend == std::string_view::npos) continue;
        std::string key = xml_unescape_vec(dblk.substr(npos + 6, nend - (npos + 6)));

        const std::size_t v0 = dblk.find("<value>");
        const std::size_t v1 = (v0 != std::string_view::npos) ? dblk.find("</value>", v0 + 7) : std::string_view::npos;
        if (v0 != std::string_view::npos && v1 != std::string_view::npos) {
            store_val(std::move(key), xml_unescape_vec(dblk.substr(v0 + 7, v1 - (v0 + 7))));
        }
    }

    // <SimpleData name="...">...</SimpleData>
    p = 0;
    while (true) {
        const std::size_t d0 = ed.find("<SimpleData", p);
        if (d0 == std::string_view::npos) break;
        const std::size_t gt = ed.find('>', d0);
        const std::size_t d1 = (gt != std::string_view::npos) ? ed.find("</SimpleData>", gt + 1) : std::string_view::npos;
        if (gt == std::string_view::npos || d1 == std::string_view::npos) break;
        const std::string_view open = ed.substr(d0, gt - d0);
        const std::string_view val = ed.substr(gt + 1, d1 - (gt + 1));
        p = d1 + 13;

        const std::size_t npos = open.find("name=");
        if (npos == std::string_view::npos || npos + 6 >= open.size()) continue;
        const char q = open[npos + 5];
        if (q != '"' && q != '\'') continue;
        const std::size_t nend = open.find(q, npos + 6);
        if (nend == std::string_view::npos) continue;
        std::string key = xml_unescape_vec(open.substr(npos + 6, nend - (npos + 6)));
        store_val(std::move(key), xml_unescape_vec(val));
    }
}

void extract_kml_geometries(std::string_view block,
                            const VectorFeature& proto,
                            std::vector<VectorFeature>& out) {
    // Handle <Polygon>...</Polygon>
    auto extract_polygons = [&](std::string_view scope) {
        std::size_t p = 0;
        while (true) {
            const std::size_t g0 = scope.find("<Polygon", p);
            if (g0 == std::string_view::npos) break;
            const std::size_t g1 = scope.find("</Polygon>", g0);
            if (g1 == std::string_view::npos) break;
            const std::string_view pblk = scope.substr(g0, g1 - g0);
            p = g1 + 10;

            VectorFeature f = proto;
            f.kind = VectorGeomKind::Polygon;
            // Outer boundary
            const std::size_t ob0 = pblk.find("<outerBoundaryIs");
            const std::size_t ob1 = (ob0 != std::string_view::npos) ? pblk.find("</outerBoundaryIs>", ob0) : std::string_view::npos;
            const std::string_view outer_scope =
                (ob0 != std::string_view::npos && ob1 != std::string_view::npos) ? pblk.substr(ob0, ob1 - ob0) : pblk;
            if (const std::size_t c0 = outer_scope.find("<coordinates>"); c0 != std::string_view::npos) {
                const std::size_t c1 = outer_scope.find("</coordinates>", c0 + 13);
                if (c1 != std::string_view::npos) {
                    parse_kml_coordinates(outer_scope.substr(c0 + 13, c1 - (c0 + 13)), f.vertices, f.has_z);
                }
            }
            strip_closing_vertex(f.vertices);

            // Inner boundaries (holes)
            std::size_t ip = 0;
            while (true) {
                const std::size_t ib0 = pblk.find("<innerBoundaryIs", ip);
                if (ib0 == std::string_view::npos) break;
                const std::size_t ib1 = pblk.find("</innerBoundaryIs>", ib0);
                if (ib1 == std::string_view::npos) break;
                const std::string_view iblk = pblk.substr(ib0, ib1 - ib0);
                ip = ib1 + 18;
                if (const std::size_t c0 = iblk.find("<coordinates>"); c0 != std::string_view::npos) {
                    const std::size_t c1 = iblk.find("</coordinates>", c0 + 13);
                    if (c1 != std::string_view::npos) {
                        std::vector<VectorVertex> hole;
                        parse_kml_coordinates(iblk.substr(c0 + 13, c1 - (c0 + 13)), hole, f.has_z);
                        strip_closing_vertex(hole);
                        if (hole.size() >= 3) f.holes.push_back(std::move(hole));
                    }
                }
            }
            if (!f.vertices.empty()) out.push_back(std::move(f));
        }
    };

    auto extract_simple = [&](std::string_view scope, std::string_view open_tag,
                              std::string_view close_tag, VectorGeomKind kind) {
        std::size_t p = 0;
        while (true) {
            const std::size_t g0 = scope.find(open_tag, p);
            if (g0 == std::string_view::npos) break;
            const std::size_t g1 = scope.find(close_tag, g0);
            if (g1 == std::string_view::npos) break;
            const std::string_view gblk = scope.substr(g0, g1 - g0);
            p = g1 + close_tag.size();

            if (const std::size_t c0 = gblk.find("<coordinates>"); c0 != std::string_view::npos) {
                const std::size_t c1 = gblk.find("</coordinates>", c0 + 13);
                if (c1 != std::string_view::npos) {
                    VectorFeature f = proto;
                    f.kind = kind;
                    parse_kml_coordinates(gblk.substr(c0 + 13, c1 - (c0 + 13)), f.vertices, f.has_z);
                    if (!f.vertices.empty()) out.push_back(std::move(f));
                }
            }
        }
    };

    extract_polygons(block);
    extract_simple(block, "<LineString", "</LineString>", VectorGeomKind::Polyline);
    extract_simple(block, "<Point", "</Point>", VectorGeomKind::Point);
}

Result<VectorDataset> parse_kml_string(std::string_view kml, const std::string& name, VectorFormat fmt) {
    VectorDataset ds;
    ds.name = name;
    ds.format = fmt;
    std::size_t pos = 0;
    while (true) {
        const std::size_t p0 = kml.find("<Placemark", pos);
        if (p0 == std::string_view::npos) break;
        const std::size_t p1 = kml.find("</Placemark>", p0);
        if (p1 == std::string_view::npos) break;
        const std::string_view block = kml.substr(p0, p1 - p0);
        pos = p1 + 12;

        VectorFeature proto;
        if (const std::size_t n0 = block.find("<name>"); n0 != std::string_view::npos) {
            const std::size_t n1 = block.find("</name>", n0 + 6);
            if (n1 != std::string_view::npos) {
                proto.id = xml_unescape_vec(block.substr(n0 + 6, n1 - (n0 + 6)));
            }
        }
        parse_kml_extended_data(block, proto);

        if (const std::size_t m0 = block.find("<MultiGeometry"); m0 != std::string_view::npos) {
            const std::size_t m1 = block.find("</MultiGeometry>", m0);
            const std::string_view mblk = (m1 != std::string_view::npos)
                                              ? block.substr(m0, m1 - m0)
                                              : block.substr(m0);
            extract_kml_geometries(mblk, proto, ds.features);
        } else {
            extract_kml_geometries(block, proto, ds.features);
        }
    }
    return ds;
}

Result<void> write_kmz(const std::filesystem::path& path, const VectorDataset& ds) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)ds;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for KMZ export");
#else
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::string kml = serialize_kml_string(ds);
    int err = 0;
    const std::string p_u8 = path_to_utf8(path);
    zip_t* za = zip_open(p_u8.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!za) return gs::core::make_error(ErrorCode::FileNotFound, "failed to create KMZ archive", p_u8);
    char* buf = static_cast<char*>(std::malloc(kml.size()));
    if (!buf) {
        zip_discard(za);
        return gs::core::make_error(ErrorCode::OutOfMemory, "KMZ allocation failed");
    }
    std::memcpy(buf, kml.data(), kml.size());
    zip_source_t* src = zip_source_buffer(za, buf, kml.size(), 1);
    if (!src || zip_file_add(za, "doc.kml", src, ZIP_FL_OVERWRITE) < 0) {
        if (src) zip_source_free(src);
        else std::free(buf);
        zip_discard(za);
        return gs::core::make_error(ErrorCode::ParseError, "failed adding doc.kml to KMZ");
    }
    if (zip_close(za) != 0) {
        zip_discard(za);
        return gs::core::make_error(ErrorCode::ParseError, "failed closing KMZ archive");
    }
    return {};
#endif
}

Result<VectorDataset> read_kmz(const std::filesystem::path& path) {
#if !GS_IO_HAS_LIBZIP
    (void)path;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for KMZ import");
#else
    int err = 0;
    const std::string p_u8 = path_to_utf8(path);
    zip_t* za = zip_open(p_u8.c_str(), ZIP_RDONLY, &err);
    if (!za) return gs::core::make_error(ErrorCode::FileNotFound, "failed to open KMZ archive", p_u8);
    zip_int64_t idx = zip_name_locate(za, "doc.kml", 0);
    if (idx < 0) {
        const zip_int64_t n = zip_get_num_entries(za, 0);
        for (zip_int64_t i = 0; i < n; ++i) {
            const char* nm = zip_get_name(za, static_cast<zip_uint64_t>(i), 0);
            if (nm && to_lower_ascii(nm).ends_with(".kml")) { idx = i; break; }
        }
    }
    if (idx < 0) {
        zip_close(za);
        return gs::core::make_error(ErrorCode::ParseError, "no .kml entry inside KMZ");
    }
    zip_stat_t st{};
    zip_stat_index(za, static_cast<zip_uint64_t>(idx), 0, &st);
    zip_file_t* zf = zip_fopen_index(za, static_cast<zip_uint64_t>(idx), 0);
    if (!zf) {
        zip_close(za);
        return gs::core::make_error(ErrorCode::ParseError, "failed opening kml inside KMZ");
    }
    std::string kml(static_cast<std::size_t>(st.size), '\0');
    zip_uint64_t total = 0;
    while (total < st.size) {
        const zip_int64_t n = zip_fread(zf, kml.data() + total, st.size - total);
        if (n < 0) {
            zip_fclose(zf);
            zip_close(za);
            return gs::core::make_error(ErrorCode::ParseError, "failed reading kml payload inside KMZ");
        }
        if (n == 0) break;
        total += static_cast<zip_uint64_t>(n);
    }
    kml.resize(static_cast<std::size_t>(total));
    zip_fclose(zf);
    zip_close(za);
    return parse_kml_string(kml, path_to_utf8(path.stem()), VectorFormat::Kmz);
#endif
}

// --- GDAL / OGR Universal Read & Write (SHP, GeoJSON, GML, GPX, MIF/TAB, DGN, E00, S-57)

#if GS_IO_HAS_GDAL
const char* ogr_driver_for(VectorFormat fmt) noexcept {
    switch (fmt) {
        case VectorFormat::Shapefile:  return "ESRI Shapefile";
        case VectorFormat::GeoJson:    return "GeoJSON";
        case VectorFormat::Gml:        return "GML";
        case VectorFormat::Gpx:        return "GPX";
        case VectorFormat::MapInfoMif: return "MapInfo File";
        case VectorFormat::MapInfoTab: return "MapInfo File";
        case VectorFormat::Dgn:        return "DGN";
        case VectorFormat::GeoPackage: return "GPKG";
        default:                       return nullptr;
    }
}

void extract_ogr_geometry(OGRGeometryH geom,
                          const VectorFeature& proto,
                          std::vector<VectorFeature>& out) {
    if (!geom) return;
    const OGRwkbGeometryType flat = wkbFlatten(OGR_G_GetGeometryType(geom));
    const bool has_z = (OGR_G_GetCoordinateDimension(geom) >= 3);

    if (flat == wkbPoint) {
        VectorFeature f = proto;
        f.kind = VectorGeomKind::Point;
        f.has_z = has_z;
        f.vertices.push_back(VectorVertex{OGR_G_GetX(geom, 0), OGR_G_GetY(geom, 0),
                                          has_z ? OGR_G_GetZ(geom, 0) : 0.0});
        out.push_back(std::move(f));
    } else if (flat == wkbLineString || flat == wkbLinearRing) {
        const int n = OGR_G_GetPointCount(geom);
        if (n >= 2) {
            VectorFeature f = proto;
            f.kind = VectorGeomKind::Polyline;
            f.has_z = has_z;
            f.vertices.reserve(static_cast<std::size_t>(n));
            for (int i = 0; i < n; ++i) {
                f.vertices.push_back(VectorVertex{OGR_G_GetX(geom, i), OGR_G_GetY(geom, i),
                                                  has_z ? OGR_G_GetZ(geom, i) : 0.0});
            }
            out.push_back(std::move(f));
        }
    } else if (flat == wkbPolygon) {
        const int rings = OGR_G_GetGeometryCount(geom);
        if (rings >= 1) {
            VectorFeature f = proto;
            f.kind = VectorGeomKind::Polygon;
            f.has_z = has_z;
            auto copy_ring = [&](OGRGeometryH r, std::vector<VectorVertex>& dst) {
                const int n = OGR_G_GetPointCount(r);
                dst.reserve(static_cast<std::size_t>(n));
                for (int i = 0; i < n; ++i) {
                    dst.push_back(VectorVertex{OGR_G_GetX(r, i), OGR_G_GetY(r, i),
                                               has_z ? OGR_G_GetZ(r, i) : 0.0});
                }
                if (dst.size() >= 4 &&
                    std::hypot(dst.front().x - dst.back().x, dst.front().y - dst.back().y) < 1e-12) {
                    dst.pop_back();
                }
            };
            copy_ring(OGR_G_GetGeometryRef(geom, 0), f.vertices);
            for (int ri = 1; ri < rings; ++ri) {
                std::vector<VectorVertex> hole;
                copy_ring(OGR_G_GetGeometryRef(geom, ri), hole);
                if (hole.size() >= 3) f.holes.push_back(std::move(hole));
            }
            if (f.vertices.size() >= 3) out.push_back(std::move(f));
        }
    } else if (flat == wkbMultiPoint || flat == wkbMultiLineString ||
               flat == wkbMultiPolygon || flat == wkbGeometryCollection) {
        const int parts = OGR_G_GetGeometryCount(geom);
        for (int p = 0; p < parts; ++p) {
            extract_ogr_geometry(OGR_G_GetGeometryRef(geom, p), proto, out);
        }
    }
}
#endif  // GS_IO_HAS_GDAL

Result<VectorDataset> read_ogr_dataset(const std::filesystem::path& path, VectorFormat fmt) {
#if !GS_IO_HAS_GDAL
    (void)path; (void)fmt;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "GDAL/OGR support was not compiled in");
#else
    ensure_ogr_registered();
    const std::string p_u8 = path_to_utf8(path);
    GDALDatasetH ds_h = GDALOpenEx(p_u8.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY,
                                   nullptr, nullptr, nullptr);
    if (!ds_h) {
        return gs::core::make_error(ErrorCode::FileNotFound, "GDAL/OGR failed to open vector file",
                                    p_u8);
    }
    struct Guard {
        GDALDatasetH h{nullptr};
        ~Guard() { if (h) GDALClose(h); }
    } guard{ds_h};

    VectorDataset out;
    out.name = path_to_utf8(path.stem());
    out.format = fmt;

    const int n_layers = GDALDatasetGetLayerCount(ds_h);
    for (int li = 0; li < n_layers; ++li) {
        OGRLayerH layer = GDALDatasetGetLayer(ds_h, li);
        if (!layer) continue;

        if (!out.crs) {
            if (OGRSpatialReferenceH srs = OGR_L_GetSpatialRef(layer)) {
                char* wkt = nullptr;
                if (OSRExportToWkt(srs, &wkt) == OGRERR_NONE && wkt) {
                    auto sc = crs::parse_wkt(wkt);
                    if (sc) out.crs = std::move(*sc);
                    CPLFree(wkt);
                }
            }
        }

        const char* lname = OGR_L_GetName(layer);
        OGRFeatureDefnH fdefn = OGR_L_GetLayerDefn(layer);
        const int n_fields = OGR_FD_GetFieldCount(fdefn);

        OGR_L_ResetReading(layer);
        while (OGRFeatureH feat = OGR_L_GetNextFeature(layer)) {
            VectorFeature proto;
            proto.layer = lname ? lname : "0";
            proto.id = std::to_string(OGR_F_GetFID(feat));
            for (int fi = 0; fi < n_fields; ++fi) {
                if (!OGR_F_IsFieldSetAndNotNull(feat, fi)) continue;
                OGRFieldDefnH fd = OGR_FD_GetFieldDefn(fdefn, fi);
                const char* fname = OGR_Fld_GetNameRef(fd);
                const OGRFieldType ft = OGR_Fld_GetType(fd);
                if (ft == OFTInteger || ft == OFTInteger64) {
                    proto.set_attr(fname, static_cast<int64_t>(OGR_F_GetFieldAsInteger64(feat, fi)));
                } else if (ft == OFTReal) {
                    proto.set_attr(fname, OGR_F_GetFieldAsDouble(feat, fi));
                } else {
                    proto.set_attr(fname, std::string(OGR_F_GetFieldAsString(feat, fi)));
                }
            }
            extract_ogr_geometry(OGR_F_GetGeometryRef(feat), proto, out.features);
            OGR_F_Destroy(feat);
        }
    }

    if (!out.crs) out.crs = read_optional_prj(path);
    return out;
#endif
}

Result<void> write_ogr_dataset(const std::filesystem::path& path,
                               const VectorDataset& ds,
                               VectorFormat fmt,
                               const VectorWriteOptions& opts) {
#if !GS_IO_HAS_GDAL
    (void)path; (void)ds; (void)fmt; (void)opts;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "GDAL/OGR support was not compiled in");
#else
    ensure_ogr_registered();
    const char* drv_name = ogr_driver_for(fmt);
    if (!drv_name) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat, "unsupported OGR write format");
    }
    GDALDriverH drv = GDALGetDriverByName(drv_name);
    if (!drv) {
        return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                    std::string("OGR driver unavailable: ") + drv_name);
    }

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::string p_u8 = path_to_utf8(path);
    if (std::filesystem::exists(path)) {
        (void)GDALDeleteDataset(drv, p_u8.c_str());
    }

    char** dsco = nullptr;
    if (fmt == VectorFormat::MapInfoMif) {
        dsco = CSLSetNameValue(dsco, "FORMAT", "MIF");
    }
    GDALDatasetH out_ds = GDALCreate(drv, p_u8.c_str(), 0, 0, 0, GDT_Unknown, dsco);
    CSLDestroy(dsco);
    if (!out_ds) {
        return gs::core::make_error(ErrorCode::ParseError, "GDALCreate vector failed", p_u8);
    }
    struct Guard {
        GDALDatasetH h{nullptr};
        ~Guard() { if (h) GDALClose(h); }
    } guard{out_ds};

    OGRSpatialReferenceH srs = nullptr;
    if (ds.crs && !ds.crs->crs_wkt2.empty()) {
        srs = OSRNewSpatialReference(ds.crs->crs_wkt2.c_str());
    }

    // Determine geometry kinds present & 3D flag
    bool any_z = opts.force_3d;
    bool has_pt = false, has_ln = false, has_pg = false;
    for (const auto& f : ds.features) {
        if (f.has_z) any_z = true;
        if (f.kind == VectorGeomKind::Point) has_pt = true;
        else if (f.kind == VectorGeomKind::Polyline) has_ln = true;
        else if (f.kind == VectorGeomKind::Polygon) has_pg = true;
    }
    const int kind_count = (has_pt ? 1 : 0) + (has_ln ? 1 : 0) + (has_pg ? 1 : 0);

    // Helper to build a schema and write a bucket of features into one OGR layer.
    auto write_ogr_layer = [&](const std::string& layer_name,
                               OGRwkbGeometryType wkb_type,
                               const std::vector<const VectorFeature*>& feats,
                               bool wrap_tracks_multiline) -> Result<void> {
        OGRLayerH layer = GDALDatasetCreateLayer(out_ds, layer_name.c_str(), srs, wkb_type, nullptr);
        if (!layer) {
            return gs::core::make_error(ErrorCode::ParseError, "GDALDatasetCreateLayer failed");
        }
        std::vector<std::pair<std::string, OGRFieldType>> schema;
        if (fmt != VectorFormat::Gpx) {
            for (const auto* f : feats) {
                for (const auto& a : f->attributes) {
                    auto it = std::find_if(schema.begin(), schema.end(),
                                           [&](const auto& p) { return p.first == a.name; });
                    if (it == schema.end()) {
                        OGRFieldType ft = OFTString;
                        if (std::holds_alternative<int64_t>(a.value)) ft = OFTInteger64;
                        else if (std::holds_alternative<double>(a.value)) ft = OFTReal;
                        schema.emplace_back(a.name, ft);
                    }
                }
            }
            if ((fmt == VectorFormat::MapInfoMif || fmt == VectorFormat::MapInfoTab) && schema.empty()) {
                schema.emplace_back("ID", OFTString);
            }
            for (const auto& [fname, ft] : schema) {
                OGRFieldDefnH fd = OGR_Fld_Create(fname.c_str(), ft);
                if (ft == OFTString) OGR_Fld_SetWidth(fd, 80);
                (void)OGR_L_CreateField(layer, fd, TRUE);
                OGR_Fld_Destroy(fd);
            }
        }

        OGRFeatureDefnH fdefn = OGR_L_GetLayerDefn(layer);
        for (const auto* fp : feats) {
            const VectorFeature& f = *fp;
            OGRFeatureH feat = OGR_F_Create(fdefn);
            for (const auto& a : f.attributes) {
                const int idx = OGR_F_GetFieldIndex(feat, a.name.c_str());
                if (idx < 0) continue;
                if (const auto* s = std::get_if<std::string>(&a.value)) {
                    OGR_F_SetFieldString(feat, idx, s->c_str());
                } else if (const auto* iv = std::get_if<int64_t>(&a.value)) {
                    OGR_F_SetFieldInteger64(feat, idx, *iv);
                } else if (const auto* dv = std::get_if<double>(&a.value)) {
                    OGR_F_SetFieldDouble(feat, idx, *dv);
                }
            }
            if (fmt == VectorFormat::Gpx && !f.id.empty()) {
                const int name_idx = OGR_F_GetFieldIndex(feat, "name");
                if (name_idx >= 0 && !OGR_F_IsFieldSetAndNotNull(feat, name_idx)) {
                    OGR_F_SetFieldString(feat, name_idx, f.id.c_str());
                }
            }

            const bool f3d = f.has_z || any_z;
            OGRGeometryH geom = nullptr;
            if (f.kind == VectorGeomKind::Point && !f.vertices.empty()) {
                geom = OGR_G_CreateGeometry(f3d ? wkbPoint25D : wkbPoint);
                if (f3d) OGR_G_SetPoint(geom, 0, f.vertices[0].x, f.vertices[0].y, f.vertices[0].z);
                else OGR_G_SetPoint_2D(geom, 0, f.vertices[0].x, f.vertices[0].y);
            } else if ((f.kind == VectorGeomKind::Polyline && f.vertices.size() >= 2) ||
                       (fmt == VectorFormat::Gpx && f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 3)) {
                OGRGeometryH ls = OGR_G_CreateGeometry(f3d ? wkbLineString25D : wkbLineString);
                for (const auto& v : f.vertices) {
                    if (f3d) OGR_G_AddPoint(ls, v.x, v.y, v.z);
                    else OGR_G_AddPoint_2D(ls, v.x, v.y);
                }
                if (f.kind == VectorGeomKind::Polygon) {
                    const auto& v0 = f.vertices.front();
                    if (f3d) OGR_G_AddPoint(ls, v0.x, v0.y, v0.z);
                    else OGR_G_AddPoint_2D(ls, v0.x, v0.y);
                }
                if (wrap_tracks_multiline) {
                    geom = OGR_G_CreateGeometry(f3d ? wkbMultiLineString25D : wkbMultiLineString);
                    OGR_G_AddGeometryDirectly(geom, ls);
                } else {
                    geom = ls;
                }
            } else if (f.kind == VectorGeomKind::Polygon && f.vertices.size() >= 3) {
                geom = OGR_G_CreateGeometry(f3d ? wkbPolygon25D : wkbPolygon);
                auto add_ring = [&](const std::vector<VectorVertex>& ring) {
                    OGRGeometryH lr = OGR_G_CreateGeometry(wkbLinearRing);
                    for (const auto& v : ring) {
                        if (f3d) OGR_G_AddPoint(lr, v.x, v.y, v.z);
                        else OGR_G_AddPoint_2D(lr, v.x, v.y);
                    }
                    if (f3d) OGR_G_AddPoint(lr, ring.front().x, ring.front().y, ring.front().z);
                    else OGR_G_AddPoint_2D(lr, ring.front().x, ring.front().y);
                    OGR_G_AddGeometryDirectly(geom, lr);
                };
                add_ring(f.vertices);
                for (const auto& h : f.holes) {
                    if (h.size() >= 3) add_ring(h);
                }
            }
            if (geom) {
                OGR_F_SetGeometryDirectly(feat, geom);
            }
            const OGRErr err = OGR_L_CreateFeature(layer, feat);
            OGR_F_Destroy(feat);
            if (err != OGRERR_NONE) {
                return gs::core::make_error(ErrorCode::ParseError, "OGR_L_CreateFeature failed");
            }
        }
        return {};
    };

    const std::string lname = ds.name.empty() ? path_to_utf8(path.stem()) : ds.name;
    Result<void> write_res{};

    if (fmt == VectorFormat::Gpx) {
        std::vector<const VectorFeature*> wpts, rtes, trks;
        for (const auto& f : ds.features) {
            if (f.kind == VectorGeomKind::Point) {
                wpts.push_back(&f);
            } else {
                const std::string ll = to_lower_ascii(f.layer);
                if (ll == "routes" || ll == "route" || f.kind == VectorGeomKind::Polygon) {
                    rtes.push_back(&f);
                } else {
                    trks.push_back(&f);
                }
            }
        }
        if (!wpts.empty()) {
            write_res = write_ogr_layer("waypoints", wkbPoint, wpts, false);
        }
        if (write_res && !rtes.empty()) {
            write_res = write_ogr_layer("routes", wkbLineString, rtes, false);
        }
        if (write_res && !trks.empty()) {
            write_res = write_ogr_layer("tracks", wkbMultiLineString, trks, true);
        }
    } else if (kind_count > 1 && (fmt == VectorFormat::GeoPackage || fmt == VectorFormat::Gml)) {
        std::vector<const VectorFeature*> pts, lns, pgs;
        for (const auto& f : ds.features) {
            if (f.kind == VectorGeomKind::Point) pts.push_back(&f);
            else if (f.kind == VectorGeomKind::Polyline) lns.push_back(&f);
            else pgs.push_back(&f);
        }
        if (!pts.empty()) {
            write_res = write_ogr_layer(lname + "_points", any_z ? wkbPoint25D : wkbPoint, pts, false);
        }
        if (write_res && !lns.empty()) {
            write_res = write_ogr_layer(lname + "_lines", any_z ? wkbLineString25D : wkbLineString, lns, false);
        }
        if (write_res && !pgs.empty()) {
            write_res = write_ogr_layer(lname + "_polygons", any_z ? wkbPolygon25D : wkbPolygon, pgs, false);
        }
    } else {
        VectorGeomKind dominant = ds.features.empty() ? VectorGeomKind::Point : ds.features[0].kind;
        OGRwkbGeometryType wkb_type = wkbUnknown;
        if (kind_count <= 1 || fmt == VectorFormat::Shapefile) {
            if (dominant == VectorGeomKind::Point) wkb_type = any_z ? wkbPoint25D : wkbPoint;
            else if (dominant == VectorGeomKind::Polyline) wkb_type = any_z ? wkbLineString25D : wkbLineString;
            else wkb_type = any_z ? wkbPolygon25D : wkbPolygon;
        }
        std::vector<const VectorFeature*> all;
        all.reserve(ds.features.size());
        for (const auto& f : ds.features) {
            if (fmt == VectorFormat::Shapefile && kind_count > 1 && f.kind != dominant) continue;
            all.push_back(&f);
        }
        write_res = write_ogr_layer(lname, wkb_type, all, false);
    }

    if (srs) OSRDestroySpatialReference(srs);
    if (!write_res) return write_res;
    if (opts.write_gsr2_sidecar) {
        write_optional_gsr2(path, ds.crs, true);
    }
    return {};
#endif
}

}  // namespace

// =============================================================================
//  VectorFeature Attribute Helpers
// =============================================================================

std::optional<double> VectorFeature::attr_double(std::string_view name) const noexcept {
    for (const auto& a : attributes) {
        if (a.name == name) {
            if (const auto* d = std::get_if<double>(&a.value)) return *d;
            if (const auto* iv = std::get_if<int64_t>(&a.value)) return static_cast<double>(*iv);
        }
    }
    return std::nullopt;
}

std::optional<std::string> VectorFeature::attr_string(std::string_view name) const {
    for (const auto& a : attributes) {
        if (a.name == name) {
            if (const auto* s = std::get_if<std::string>(&a.value)) return *s;
        }
    }
    return std::nullopt;
}

void VectorFeature::set_attr(std::string name, VectorAttrValue val) {
    for (auto& a : attributes) {
        if (a.name == name) {
            a.value = std::move(val);
            return;
        }
    }
    attributes.push_back(VectorAttr{std::move(name), std::move(val)});
}

// =============================================================================
//  Format Detection & Registry
// =============================================================================

VectorFormat detect_vector_format(const std::filesystem::path& path) noexcept {
    const std::string ext = to_lower_ascii(path_to_utf8(path.extension()));
    if (ext == ".shp") return VectorFormat::Shapefile;
    if (ext == ".dxf") return VectorFormat::Dxf;
    if (ext == ".geojson" || ext == ".json") return VectorFormat::GeoJson;
    if (ext == ".gml") return VectorFormat::Gml;
    if (ext == ".kml") return VectorFormat::Kml;
    if (ext == ".kmz") return VectorFormat::Kmz;
    if (ext == ".gpx") return VectorFormat::Gpx;
    if (ext == ".mif") return VectorFormat::MapInfoMif;
    if (ext == ".tab") return VectorFormat::MapInfoTab;
    if (ext == ".bna") return VectorFormat::Bna;
    if (ext == ".gsb") return VectorFormat::Gsb;
    if (ext == ".dgn") return VectorFormat::Dgn;
    if (ext == ".e00") return VectorFormat::E00;
    if (ext == ".000") return VectorFormat::S57;
    if (ext == ".sp1" || ext == ".p1" || ext == ".seg") return VectorFormat::SegP1;
    if (ext == ".ply") return VectorFormat::Ply;
    if (ext == ".vtk") return VectorFormat::Vtk;
    if (ext == ".gpkg") return VectorFormat::GeoPackage;
    return VectorFormat::Auto;
}

std::string_view vector_format_name(VectorFormat fmt) noexcept {
    switch (fmt) {
        case VectorFormat::Shapefile:  return "ESRI Shapefile";
        case VectorFormat::Dxf:        return "AutoCAD DXF";
        case VectorFormat::GeoJson:    return "GeoJSON";
        case VectorFormat::Gml:        return "GML";
        case VectorFormat::Kml:        return "KML";
        case VectorFormat::Kmz:        return "KMZ";
        case VectorFormat::Gpx:        return "GPX";
        case VectorFormat::MapInfoMif: return "MapInfo MIF";
        case VectorFormat::MapInfoTab: return "MapInfo TAB";
        case VectorFormat::Bna:        return "Atlas BNA";
        case VectorFormat::Gsb:        return "Golden Software Boundary (GSB)";
        case VectorFormat::Dgn:        return "MicroStation DGN";
        case VectorFormat::E00:        return "Arc/Info E00";
        case VectorFormat::S57:        return "IHO S-57";
        case VectorFormat::SegP1:      return "SEG-P1";
        case VectorFormat::Ply:        return "Stanford PLY";
        case VectorFormat::Vtk:        return "VTK PolyData";
        case VectorFormat::GeoPackage: return "GeoPackage";
        default:                       return "Auto";
    }
}

std::vector<VectorFormat> supported_vector_formats() {
    return {
        VectorFormat::Shapefile, VectorFormat::Dxf, VectorFormat::GeoJson, VectorFormat::Gml,
        VectorFormat::Kml, VectorFormat::Kmz, VectorFormat::Gpx, VectorFormat::MapInfoMif,
        VectorFormat::MapInfoTab, VectorFormat::Bna, VectorFormat::Gsb, VectorFormat::Dgn,
        VectorFormat::E00, VectorFormat::S57, VectorFormat::SegP1, VectorFormat::Ply,
        VectorFormat::Vtk,
    };
}

// =============================================================================
//  Universal Read / Write Dispatch
// =============================================================================

Result<VectorDataset> read_vector_file(const std::filesystem::path& path, VectorFormat format_hint) try {
    const VectorFormat fmt = (format_hint == VectorFormat::Auto) ? detect_vector_format(path) : format_hint;
    switch (fmt) {
        case VectorFormat::Dxf:   return read_dxf_native(path);
        case VectorFormat::Bna:   return read_bna(path);
        case VectorFormat::Gsb:   return read_gsb(path);
        case VectorFormat::SegP1: return read_segp1(path);
        case VectorFormat::Ply:   return read_ply(path);
        case VectorFormat::Vtk:   return read_vtk_polydata(path);
        case VectorFormat::Kml: {
            auto txt = read_text_file(path);
            if (!txt) return txt.error();
            return parse_kml_string(*txt, path_to_utf8(path.stem()), VectorFormat::Kml);
        }
        case VectorFormat::Kmz:   return read_kmz(path);
        case VectorFormat::Shapefile:
        case VectorFormat::GeoJson:
        case VectorFormat::Gml:
        case VectorFormat::Gpx:
        case VectorFormat::MapInfoMif:
        case VectorFormat::MapInfoTab:
        case VectorFormat::Dgn:
        case VectorFormat::E00:
        case VectorFormat::S57:
        case VectorFormat::GeoPackage:
            return read_ogr_dataset(path, fmt);
        default:
            return read_ogr_dataset(path, VectorFormat::Auto);
    }
} GS_IO_CATCH_ALLOC("read_vector_file")

Result<void> write_vector_file(const std::filesystem::path& path,
                               const VectorDataset& dataset,
                               const VectorWriteOptions& opts) {
    const VectorFormat fmt =
        (opts.format == VectorFormat::Auto) ? detect_vector_format(path) : opts.format;
    switch (fmt) {
        case VectorFormat::Dxf:   return write_dxf_native(path, dataset, opts);
        case VectorFormat::Bna:   return write_bna(path, dataset);
        case VectorFormat::Gsb:   return write_gsb(path, dataset);
        case VectorFormat::SegP1: return write_segp1(path, dataset);
        case VectorFormat::Ply:   return write_ply(path, dataset, opts.ply_binary);
        case VectorFormat::Vtk:   return write_vtk_polydata(path, dataset);
        case VectorFormat::Kml:   return write_text_file(path, serialize_kml_string(dataset));
        case VectorFormat::Kmz:   return write_kmz(path, dataset);
        case VectorFormat::Shapefile:
        case VectorFormat::GeoJson:
        case VectorFormat::Gml:
        case VectorFormat::Gpx:
        case VectorFormat::MapInfoMif:
        case VectorFormat::MapInfoTab:
        case VectorFormat::Dgn:
        case VectorFormat::GeoPackage:
            return write_ogr_dataset(path, dataset, fmt, opts);
        default:
            return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                        "unsupported vector write format", path_to_utf8(path));
    }
}

// =============================================================================
//  Ch. 8 `Export Contours` Helpers (64-bit DXF & 3D Shapefile)
// =============================================================================

Result<void> export_contours_dxf_64bit(const std::filesystem::path& path,
                                       std::span<const ContourLine> contours,
                                       bool use_3d_polyline,
                                       const std::optional<crs::SpatialReferenceSidecar>& crs) {
    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.crs = crs;
    for (std::size_t i = 0; i < contours.size(); ++i) {
        const auto& cl = contours[i];
        if (cl.points.size() < 2) continue;
        VectorFeature f;
        f.id = "C" + std::to_string(i + 1);
        f.layer = cl.is_major ? "MAJOR_CONTOURS" : "MINOR_CONTOURS";
        f.kind = (cl.closed && cl.points.size() >= 3) ? VectorGeomKind::Polygon : VectorGeomKind::Polyline;
        f.has_z = true;
        f.vertices.reserve(cl.points.size());
        for (const auto& p : cl.points) {
            f.vertices.push_back(VectorVertex{p.x, p.y, cl.z_level});
        }
        ds.features.push_back(std::move(f));
    }
    VectorWriteOptions opts;
    opts.format = VectorFormat::Dxf;
    opts.dxf_use_lwpolyline = !use_3d_polyline;
    opts.force_3d = true;
    opts.write_prj_sidecar = crs.has_value();
    opts.write_gsr2_sidecar = crs.has_value();
    return write_vector_file(path, ds, opts);
}

Result<void> export_contours_shp_3d(const std::filesystem::path& path,
                                    std::span<const ContourLine> contours,
                                    const std::optional<crs::SpatialReferenceSidecar>& crs) {
    VectorDataset ds;
    ds.name = path_to_utf8(path.stem());
    ds.crs = crs;
    for (std::size_t i = 0; i < contours.size(); ++i) {
        const auto& cl = contours[i];
        if (cl.points.size() < 2) continue;
        VectorFeature f;
        f.id = "C" + std::to_string(i + 1);
        f.kind = VectorGeomKind::Polyline;
        f.has_z = true;
        f.vertices.reserve(cl.points.size() + (cl.closed ? 1 : 0));
        for (const auto& p : cl.points) {
            f.vertices.push_back(VectorVertex{p.x, p.y, cl.z_level});
        }
        if (cl.closed) {
            f.vertices.push_back(VectorVertex{cl.points.front().x, cl.points.front().y, cl.z_level});
        }
        f.set_attr("ZLEVEL", cl.z_level);
        f.set_attr("MAJOR", static_cast<int64_t>(cl.is_major ? 1 : 0));
        ds.features.push_back(std::move(f));
    }
    VectorWriteOptions opts;
    opts.format = VectorFormat::Shapefile;
    opts.force_3d = true;
    opts.write_prj_sidecar = crs.has_value();
    opts.write_gsr2_sidecar = crs.has_value();
    return write_vector_file(path, ds, opts);
}

}  // namespace gs::io
