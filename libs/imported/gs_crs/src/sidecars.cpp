// =============================================================================
//  gs_crs/sidecars.cpp — Spatial reference sidecar I/O implementation
//  (Task T-018, Spec Ch. 27, Doc 04 §4).
// =============================================================================

#include "sidecars.hpp"
#include "proj_env.hpp"

#include <gs/core/types.hpp>

#include <proj.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <cstddef>
#include <cstdio>
#include <exception>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef ERROR
#undef ERROR
#endif
#elif defined(__linux__)
#include <unistd.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include "gs/core/charconv.hpp"

namespace gs::crs {

namespace {

using core::ErrorCode;
using core::make_error;
using core::ok_result;
using core::Result;

// --- Small string helpers ----------------------------------------------------
[[nodiscard]] bool is_ascii_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

[[nodiscard]] std::string_view trim_view(std::string_view s) noexcept {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && is_ascii_space(s[b])) ++b;
    while (e > b && is_ascii_space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

[[nodiscard]] std::string trim_copy(std::string_view s) {
    return std::string(trim_view(s));
}

[[nodiscard]] std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc - 'A' + 'a');
    }
    return out;
}

[[nodiscard]] std::string to_upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'a' && uc <= 'z') c = static_cast<char>(uc - 'a' + 'A');
    }
    return out;
}

[[nodiscard]] bool is_all_digits(std::string_view s) noexcept {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// Strips a UTF-8 BOM and reports whether a UTF-16/32 BOM was found.
[[nodiscard]] bool strip_bom(std::string& text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
        return false;
    }
    if (text.size() >= 2) {
        const unsigned char b0 = static_cast<unsigned char>(text[0]);
        const unsigned char b1 = static_cast<unsigned char>(text[1]);
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) return true;
    }
    return false;
}

[[nodiscard]] bool parse_double_strict(std::string_view s, double& out) {
    s = trim_view(s);
    if (s.empty()) return false;
    double v = 0.0;
    const char* b = s.data();
    const char* e = b + s.size();
    const auto [ptr, ec] = gs::core::from_chars(b, e, v);
    if (ec != std::errc{} || ptr != e) return false;
    if (!std::isfinite(v)) return false;
    out = v;
    return true;
}

[[nodiscard]] bool parse_int_strict(std::string_view s, std::int64_t& out) {
    s = trim_view(s);
    if (s.empty()) return false;
    std::int64_t v = 0;
    const char* b = s.data();
    const char* e = b + s.size();
    const auto [ptr, ec] = gs::core::from_chars(b, e, v);
    if (ec != std::errc{} || ptr != e) return false;
    out = v;
    return true;
}

[[nodiscard]] std::string format_double(double v) {
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec != std::errc{}) return "0";
    return std::string(buf, ptr);
}

// Replaces every whitespace run that contains a newline / carriage return /
// tab (i.e. pretty-printing layout whitespace) with a single space, keeping
// ordinary spaces (including those inside quoted CRS names) untouched.
[[nodiscard]] std::string collapse_pretty_wkt(std::string_view wkt) {
    std::string out;
    out.reserve(wkt.size());
    std::size_t i = 0;
    while (i < wkt.size()) {
        if (is_ascii_space(wkt[i])) {
            std::size_t j = i;
            bool has_break = false;
            while (j < wkt.size() && is_ascii_space(wkt[j])) {
                if (wkt[j] == '\n' || wkt[j] == '\r' || wkt[j] == '\t') has_break = true;
                ++j;
            }
            if (has_break) {
                out.push_back(' ');
            } else {
                out.append(wkt.substr(i, j - i));
            }
            i = j;
        } else {
            out.push_back(wkt[i]);
            ++i;
        }
    }
    return out;
}

// --- RAII wrappers for PROJ objects ------------------------------------------
struct PjDeleter {
    void operator()(PJ* p) const noexcept {
        if (p) proj_destroy(p);
    }
};
using PjPtr = std::unique_ptr<PJ, PjDeleter>;

struct CtxDeleter {
    void operator()(PJ_CONTEXT* c) const noexcept {
        if (c) proj_context_destroy(c);
    }
};
using CtxPtr = std::unique_ptr<PJ_CONTEXT, CtxDeleter>;

struct ListDeleter {
    void operator()(PJ_OBJ_LIST* l) const noexcept {
        if (l) proj_list_destroy(l);
    }
};
using ListPtr = std::unique_ptr<PJ_OBJ_LIST, ListDeleter>;

[[nodiscard]] CtxPtr make_proj_context() {
    CtxPtr ctx(proj_context_create());
    if (ctx) {
        configure_proj_context(ctx.get());
        (void)proj_log_level(ctx.get(), PJ_LOG_NONE);
    }
    return ctx;
}

[[nodiscard]] std::string proj_error_text(PJ_CONTEXT* ctx) {
    const int err = proj_context_errno(ctx);
    const char* s = proj_context_errno_string(ctx, err);
    return s ? std::string(s) : std::string("unknown PROJ error");
}

// Copies PROJ's transient WKT string into a std::string, trimming trailing
// whitespace. Returns an empty string when PROJ cannot produce the format.
[[nodiscard]] std::string export_wkt(PJ_CONTEXT* ctx, const PJ* pj, PJ_WKT_TYPE type) {
    const char* raw = proj_as_wkt(ctx, pj, type, nullptr);
    if (!raw) return {};
    std::string s(raw);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    return s;
}

// --- CRS normalisation -------------------------------------------------------
[[nodiscard]] std::string canonical_unit_label(bool geographic,
                                               const std::string& proj_unit_name,
                                               double to_meter) {
    if (geographic) return "degree";
    const auto near = [](double a, double b) {
        return std::fabs(a - b) <= 1e-10 * std::max(1.0, std::fabs(b));
    };
    if (to_meter > 0.0) {
        if (near(to_meter, 1.0)) return "meter";
        if (near(to_meter, 0.3048)) return "foot";
        if (near(to_meter, 0.3048006096012192)) return "US survey foot";
        if (near(to_meter, 1000.0)) return "kilometer";
        if (near(to_meter, 1609.344)) return "statute mile";
        if (near(to_meter, 0.0254)) return "inch";
        if (near(to_meter, 0.9144)) return "yard";
        if (near(to_meter, 1852.0)) return "nautical mile";
    }
    if (!proj_unit_name.empty()) return to_lower(proj_unit_name);
    return "unknown";
}

[[nodiscard]] bool is_geographic_type(PJ_TYPE type) noexcept {
    switch (type) {
        case PJ_TYPE_GEOGRAPHIC_2D_CRS:
        case PJ_TYPE_GEOGRAPHIC_3D_CRS:
        case PJ_TYPE_GEODETIC_CRS:
        case PJ_TYPE_GEOGRAPHIC_CRS:
            return true;
        default:
            return false;
    }
}

// Identifies an un-tagged CRS against the EPSG registry and returns the best
// high-confidence, non-deprecated, equivalent EPSG candidate.
[[nodiscard]] PjPtr try_snap_to_epsg(PJ_CONTEXT* ctx, const PJ* pj) {
    int* confidence = nullptr;
    ListPtr list(proj_identify(ctx, pj, "EPSG", nullptr, &confidence));
    PjPtr result;
    if (list && confidence) {
        const int count = proj_list_get_count(list.get());
        for (int i = 0; i < count; ++i) {
            if (confidence[i] < 25) continue;
            PJ* cand = proj_list_get(ctx, list.get(), i);
            if (!cand) continue;
            const char* auth = proj_get_id_auth_name(cand, 0);
            const char* code = proj_get_id_code(cand, 0);
            bool equivalent = false;
            std::string id;
            if (auth && code && std::string_view(auth) == "EPSG" && !proj_is_deprecated(cand)) {
                equivalent =
                    proj_is_equivalent_to(cand, pj, PJ_COMP_EQUIVALENT) != 0 ||
                    proj_is_equivalent_to(cand, pj, PJ_COMP_EQUIVALENT_EXCEPT_AXIS_ORDER_GEOGCRS) != 0;
                if (equivalent) id = std::string("EPSG:") + code;
            }
            proj_destroy(cand);
            if (equivalent) {
                // Re-create from the registry so the canonical definition
                // (datum ensemble, usage, axis order) is used, not the
                // lightweight object returned by proj_identify().
                result.reset(proj_create(ctx, id.c_str()));
                if (result && !proj_is_crs(result.get())) result.reset();
                break;
            }
        }
    }
    if (confidence) proj_int_list_destroy(confidence);
    return result;
}

[[nodiscard]] Result<SpatialReferenceSidecar> normalize_pj(PJ_CONTEXT* ctx, PjPtr pj, SidecarWarp warp) {
    if (!pj) return core::unexpected(make_error(ErrorCode::ParseError, "null CRS object"));
    if (!proj_is_crs(pj.get())) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "text does not define a coordinate reference system"));
    }

    const char* auth0 = proj_get_id_auth_name(pj.get(), 0);
    const char* code0 = proj_get_id_code(pj.get(), 0);
    const bool has_epsg_id = auth0 && code0 && std::string_view(auth0) == "EPSG";
    if (has_epsg_id) {
        const std::string id = std::string("EPSG:") + code0;
        PjPtr canonical(proj_create(ctx, id.c_str()));
        if (canonical && proj_is_crs(canonical.get()) &&
            (proj_is_equivalent_to(canonical.get(), pj.get(), PJ_COMP_EQUIVALENT) != 0 ||
             proj_is_equivalent_to(canonical.get(), pj.get(), PJ_COMP_EQUIVALENT_EXCEPT_AXIS_ORDER_GEOGCRS) != 0)) {
            pj = std::move(canonical);
        }
    } else {
        if (PjPtr snapped = try_snap_to_epsg(ctx, pj.get())) pj = std::move(snapped);
    }

    std::string wkt2 = export_wkt(ctx, pj.get(), PJ_WKT2_2019);
    if (wkt2.empty()) wkt2 = export_wkt(ctx, pj.get(), PJ_WKT2_2019_SIMPLIFIED);
    if (wkt2.empty()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "PROJ could not export WKT2",
                                           proj_error_text(ctx)));
    }
    const std::string esri = export_wkt(ctx, pj.get(), PJ_WKT1_ESRI);

    SpatialReferenceSidecar out;
    out.crs_wkt2 = std::move(wkt2);
    out.crs_wkt1_esri = esri;
    out.warp = std::move(warp);

    const char* name = proj_get_name(pj.get());
    out.name = name ? name : "";

    const PJ_TYPE type = proj_get_type(pj.get());
    out.geographic = is_geographic_type(type);

    const char* fauth = proj_get_id_auth_name(pj.get(), 0);
    const char* fcode = proj_get_id_code(pj.get(), 0);
    if (fauth && fcode && *fauth && *fcode) {
        out.authority = fauth;
        if (std::string_view(fauth) == "EPSG") {
            std::int64_t code = 0;
            if (parse_int_strict(fcode, code) && code > 0 && code <= 99'999'999) {
                out.epsg = static_cast<std::int32_t>(code);
            }
        }
    } else {
        out.authority.clear();
    }

    // Horizontal coordinate system units.
    out.linear_units = "meter";
    out.linear_unit_to_meter = 1.0;
    out.proj_unit_name.clear();
    if (PJ* cs = proj_crs_get_coordinate_system(ctx, pj.get())) {
        if (proj_cs_get_axis_count(ctx, cs) > 0) {
            const char* unit_name = nullptr;
            double conv = 0.0;
            if (proj_cs_get_axis_info(ctx, cs, 0, nullptr, nullptr, nullptr, &conv, &unit_name, nullptr,
                                      nullptr)) {
                out.linear_unit_to_meter = conv;
                out.proj_unit_name = unit_name ? unit_name : "";
                out.linear_units = canonical_unit_label(out.geographic, out.proj_unit_name, conv);
            }
        }
        proj_destroy(cs);
    }
    return out;
}

// Builds a PJ* from a PROJ definition string (append "+type=crs" when absent).
[[nodiscard]] PjPtr create_from_proj_string(PJ_CONTEXT* ctx, std::string_view proj_string,
                                            std::string& detail) {
    std::string def(trim_view(proj_string));
    if (to_lower(def).find("+type=crs") == std::string::npos) {
        def += " +type=crs";
    }
    PjPtr pj(proj_create(ctx, def.c_str()));
    if (!pj) detail = proj_error_text(ctx);
    return pj;
}

// Resolves the CRS stored on a sidecar value into a PROJ object.
[[nodiscard]] Result<PjPtr> resolve_sidecar_pj(PJ_CONTEXT* ctx, const SpatialReferenceSidecar& sidecar) {
    std::string_view src;
    if (!sidecar.crs_wkt2.empty()) {
        src = sidecar.crs_wkt2;
    } else if (!sidecar.crs_wkt1_esri.empty()) {
        src = sidecar.crs_wkt1_esri;
    } else {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "sidecar has no CRS definition"));
    }
    std::string text(src);
    PjPtr pj(proj_create_from_wkt(ctx, text.c_str(), nullptr, nullptr, nullptr));
    if (!pj) {
        return core::unexpected(make_error(ErrorCode::ParseError, "failed to parse sidecar CRS",
                                           proj_error_text(ctx)));
    }
    if (!proj_is_crs(pj.get())) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "sidecar CRS text does not define a CRS"));
    }
    return pj;
}

// Re-normalises a sidecar's CRS (canonical WKT2, EPSG id, units) and keeps its
// warp section.
[[nodiscard]] Result<SpatialReferenceSidecar> normalize_sidecar(const SpatialReferenceSidecar& sidecar) {
    if (!sidecar.has_crs()) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "sidecar has no CRS definition"));
    }
    CtxPtr ctx = make_proj_context();
    if (!ctx) return core::unexpected(make_error(ErrorCode::OutOfMemory, "cannot create PROJ context"));
    auto pj = resolve_sidecar_pj(ctx.get(), sidecar);
    if (!pj) return core::unexpected(pj.error());
    return normalize_pj(ctx.get(), std::move(pj.value()), sidecar.warp);
}

// --- EPSG text parsing -------------------------------------------------------
[[nodiscard]] Result<std::int32_t> parse_epsg_text(std::string_view text) {
    std::string t = trim_copy(text);
    const std::string lower = to_lower(t);
    if (lower.rfind("epsg:", 0) == 0) {
        t.erase(0, 5);
    } else if (lower.rfind("epsg::", 0) == 0) {
        t.erase(0, 6);
    } else if (lower.find("epsg") != std::string::npos && lower.find("::") != std::string::npos) {
        const auto pos = t.rfind(':');
        t = pos == std::string::npos ? std::string() : t.substr(pos + 1);
    }
    t = trim_copy(t);
    if (!is_all_digits(t)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "invalid EPSG code", std::string(text)));
    }
    std::int64_t code = 0;
    if (!parse_int_strict(t, code) || code <= 0 || code > 99'999'999) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "EPSG code out of range", std::string(text)));
    }
    return static_cast<std::int32_t>(code);
}

// --- XML escaping ------------------------------------------------------------
[[nodiscard]] std::string xml_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '\r': out += "&#13;";  break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

[[nodiscard]] std::string xml_decode(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    const auto append_utf8 = [&out](unsigned long cp) {
        if (cp == 0 || cp > 0x10FFFF) {
            out.push_back('?');
        } else if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    while (i < text.size()) {
        if (text[i] != '&') {
            out.push_back(text[i++]);
            continue;
        }
        const std::size_t semi = text.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(text[i++]);
            continue;
        }
        const std::string_view ent = text.substr(i + 1, semi - i - 1);
        bool handled = true;
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (ent.size() >= 2 && ent[0] == '#') {
            unsigned long cp = 0;
            bool ok = false;
            if (ent[1] == 'x' || ent[1] == 'X') {
                const std::string_view hex = ent.substr(2);
                ok = !hex.empty() && hex.size() <= 8;
                for (char c : hex) {
                    if (!ok) break;
                    if (c >= '0' && c <= '9') cp = cp * 16 + static_cast<unsigned long>(c - '0');
                    else if (c >= 'a' && c <= 'f') cp = cp * 16 + static_cast<unsigned long>(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') cp = cp * 16 + static_cast<unsigned long>(c - 'A' + 10);
                    else ok = false;
                }
            } else {
                const std::string_view dec = ent.substr(1);
                ok = is_all_digits(dec) && dec.size() <= 9;
                for (char c : dec) {
                    if (!ok) break;
                    cp = cp * 10 + static_cast<unsigned long>(c - '0');
                }
            }
            if (ok) append_utf8(cp);
            else handled = false;
        } else {
            handled = false;
        }
        if (handled) {
            i = semi + 1;
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

// --- JSON helpers ------------------------------------------------------------
using Json = nlohmann::ordered_json;

[[nodiscard]] Result<Json> parse_json_document(std::string_view text_in) {
    std::string text(text_in);
    if (strip_bom(text)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 JSON sidecars are not supported"));
    }
    Json doc;
    try {
        doc = Json::parse(text);
    } catch (const std::exception& e) {
        return core::unexpected(make_error(ErrorCode::ParseError, "invalid JSON sidecar", e.what()));
    }
    return doc;
}

}  // namespace

// =============================================================================
//  Format names
// =============================================================================
const char* sidecar_format_name(SidecarFormat format) noexcept {
    switch (format) {
        case SidecarFormat::Wkt:          return "wkt";
        case SidecarFormat::EsriPrj:      return "prj";
        case SidecarFormat::AuxXml:       return "aux.xml";
        case SidecarFormat::Gsr2Json:     return "gsr2";
        case SidecarFormat::GsrLegacyIni: return "gsr";
    }
    return "unknown";
}

std::optional<SidecarFormat> parse_sidecar_format(std::string_view name) noexcept {
    std::string n;
    n.reserve(name.size());
    for (char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc == ' ' || uc == '_' || uc == '-' || uc == '\t') continue;
        n.push_back(uc >= 'A' && uc <= 'Z' ? static_cast<char>(uc - 'A' + 'a') : static_cast<char>(uc));
    }
    if (!n.empty() && n.front() == '.') n.erase(n.begin());
    n.erase(std::remove(n.begin(), n.end(), '.'), n.end());
    if (n == "wkt" || n == "wkt2" || n == "wkt2019" || n == "isowkt" || n == "wkt22019") {
        return SidecarFormat::Wkt;
    }
    if (n == "prj" || n == "esriprj" || n == "esriwkt" || n == "wkt1esri" || n == "wkt1") {
        return SidecarFormat::EsriPrj;
    }
    if (n == "auxxml" || n == "pam" || n == "pamdataset" || n == "xml") {
        return SidecarFormat::AuxXml;
    }
    if (n == "gsr2" || n == "gsr2json" || n == "json") return SidecarFormat::Gsr2Json;
    if (n == "gsr" || n == "ini" || n == "legacyini" || n == "gsrini") return SidecarFormat::GsrLegacyIni;
    return std::nullopt;
}

std::optional<SidecarFormat> sidecar_format_from_path(const std::filesystem::path& path) noexcept {
    std::string name = path.filename().string();
    for (char& c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc - 'A' + 'a');
    }
    const auto ends = [&name](std::string_view suffix) {
        return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if (ends(".aux.xml")) return SidecarFormat::AuxXml;
    if (ends(".wkt")) return SidecarFormat::Wkt;
    if (ends(".prj")) return SidecarFormat::EsriPrj;
    if (ends(".xml")) return SidecarFormat::AuxXml;
    if (ends(".gsr2")) return SidecarFormat::Gsr2Json;
    if (ends(".gsr")) return SidecarFormat::GsrLegacyIni;
    return std::nullopt;
}

// =============================================================================
//  CRS parsing / normalisation
// =============================================================================
Result<SpatialReferenceSidecar> parse_wkt(std::string_view wkt_in) {
    std::string text(wkt_in);
    if (strip_bom(text)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 WKT sidecars are not supported"));
    }
    const std::string t = trim_copy(text);
    if (t.empty()) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "empty CRS text"));
    }
    const char first = t.front();
    if (first == '{' || first == '[') {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "text is not a WKT CRS definition",
                                           "expected WKT, EPSG code or PROJ string"));
    }
    if (first == '<') {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "XML text is not a WKT CRS definition"));
    }

    CtxPtr ctx = make_proj_context();
    if (!ctx) return core::unexpected(make_error(ErrorCode::OutOfMemory, "cannot create PROJ context"));

    // PROJ definition string ("+proj=...").
    if (first == '+') {
        std::string detail;
        PjPtr pj = create_from_proj_string(ctx.get(), t, detail);
        if (!pj) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "failed to parse PROJ string", detail));
        }
        return normalize_pj(ctx.get(), std::move(pj), SidecarWarp{});
    }

    // Authority identifier: "EPSG:4326", "epsg::4326", URN, or bare digits.
    const std::string upper = to_upper(t);
    std::string authority_id;
    if (upper.rfind("EPSG::", 0) == 0) {
        authority_id = "EPSG:" + t.substr(6);
    } else if (upper.rfind("EPSG:", 0) == 0 || upper.rfind("URN:OGC:DEF:CRS:", 0) == 0) {
        authority_id = t;
    } else if (is_all_digits(t)) {
        authority_id = "EPSG:" + t;
    }
    if (!authority_id.empty()) {
        PjPtr pj(proj_create(ctx.get(), authority_id.c_str()));
        if (!pj) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "unknown CRS authority identifier", t));
        }
        if (!proj_is_crs(pj.get())) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "authority identifier is not a CRS", t));
        }
        return normalize_pj(ctx.get(), std::move(pj), SidecarWarp{});
    }

    // WKT (WKT1 GDAL, ESRI WKT1, ISO WKT2:2019/2015).
    std::string wkt_text = t;
    PjPtr pj(proj_create_from_wkt(ctx.get(), wkt_text.c_str(), nullptr, nullptr, nullptr));
    if (!pj) {
        return core::unexpected(make_error(ErrorCode::ParseError, "failed to parse WKT",
                                           proj_error_text(ctx.get())));
    }
    if (!proj_is_crs(pj.get())) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "WKT does not define a coordinate reference system"));
    }
    return normalize_pj(ctx.get(), std::move(pj), SidecarWarp{});
}

Result<SpatialReferenceSidecar> sidecar_from_epsg(int code) {
    if (code <= 0 || code > 99'999'999) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "EPSG code out of range",
                                           std::to_string(code)));
    }
    CtxPtr ctx = make_proj_context();
    if (!ctx) return core::unexpected(make_error(ErrorCode::OutOfMemory, "cannot create PROJ context"));
    const std::string id = "EPSG:" + std::to_string(code);
    PjPtr pj(proj_create(ctx.get(), id.c_str()));
    if (!pj) {
        return core::unexpected(make_error(ErrorCode::ParseError, "unknown EPSG code", id));
    }
    if (!proj_is_crs(pj.get())) {
        return core::unexpected(make_error(ErrorCode::ParseError, "EPSG code is not a CRS", id));
    }
    return normalize_pj(ctx.get(), std::move(pj), SidecarWarp{});
}

Result<SpatialReferenceSidecar> sidecar_from_proj_string(std::string_view proj_string) {
    std::string t = trim_copy(proj_string);
    if (strip_bom(t)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 text is not supported"));
    }
    if (t.empty()) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "empty PROJ string"));
    }
    if (t.front() != '+') {
        return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                           "PROJ string must start with '+'", t));
    }
    CtxPtr ctx = make_proj_context();
    if (!ctx) return core::unexpected(make_error(ErrorCode::OutOfMemory, "cannot create PROJ context"));
    std::string detail;
    PjPtr pj = create_from_proj_string(ctx.get(), t, detail);
    if (!pj) {
        return core::unexpected(make_error(ErrorCode::ParseError,
                                           "failed to parse PROJ string", detail));
    }
    if (!proj_is_crs(pj.get())) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "PROJ string does not define a CRS"));
    }
    return normalize_pj(ctx.get(), std::move(pj), SidecarWarp{});
}

Result<std::string> to_wkt2(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    return normalized.value().crs_wkt2 + "\n";
}

Result<std::string> to_esri_wkt(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    const std::string& esri = normalized.value().crs_wkt1_esri;
    if (esri.empty()) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "CRS cannot be represented as ESRI WKT1",
                                           normalized.value().name));
    }
    return esri;
}

bool crs_equivalent(std::string_view wkt_a, std::string_view wkt_b) {
    auto a = parse_wkt(wkt_a);
    auto b = parse_wkt(wkt_b);
    if (!a || !b) return false;
    CtxPtr ctx = make_proj_context();
    if (!ctx) return false;
    std::string ta = a.value().crs_wkt2;
    std::string tb = b.value().crs_wkt2;
    PjPtr pa(proj_create_from_wkt(ctx.get(), ta.c_str(), nullptr, nullptr, nullptr));
    PjPtr pb(proj_create_from_wkt(ctx.get(), tb.c_str(), nullptr, nullptr, nullptr));
    if (!pa || !pb) return false;
    return proj_is_equivalent_to(pa.get(), pb.get(),
                                 PJ_COMP_EQUIVALENT_EXCEPT_AXIS_ORDER_GEOGCRS) != 0;
}

// =============================================================================
//  Serializers
// =============================================================================
Result<std::string> serialize_wkt(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    return normalized.value().crs_wkt2 + "\n";
}

Result<std::string> serialize_prj(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    const std::string& esri = normalized.value().crs_wkt1_esri;
    if (esri.empty()) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "CRS cannot be represented as ESRI WKT1"));
    }
    return esri + "\n";
}

Result<std::string> serialize_aux_xml(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    const std::string& wkt2 = normalized.value().crs_wkt2;

    std::string out;
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<PAMDataset>\n";
    out += "  <SRS dataAxisToSRSAxisMapping=\"1,2\">";
    out += xml_escape(wkt2);
    out += "</SRS>\n";
    out += "  <Metadata>\n";
    out += "    <MDI key=\"AREA_OR_POINT\">Area</MDI>\n";
    out += "  </Metadata>\n";
    out += "</PAMDataset>\n";
    return out;
}

Result<std::string> serialize_gsr2_json(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    const SpatialReferenceSidecar& norm = normalized.value();

    std::string method = norm.warp.method.empty() ? std::string("Affine") : norm.warp.method;
    for (const SidecarControlPoint& cp : norm.warp.control_points) {
        if (!std::isfinite(cp.src_x) || !std::isfinite(cp.src_y) || !std::isfinite(cp.dst_x) ||
            !std::isfinite(cp.dst_y)) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "non-finite control point coordinate",
                                               cp.id));
        }
    }

    try {
        Json doc = Json::object();
        doc["format"] = "gsr2";
        doc["version"] = 2;
        doc["crs_wkt2"] = norm.crs_wkt2;
        if (norm.epsg) doc["epsg"] = *norm.epsg;
        doc["linear_units"] = norm.linear_units.empty() ? std::string("meter") : norm.linear_units;

        Json warp = Json::object();
        warp["method"] = method;
        Json points = Json::array();
        for (const SidecarControlPoint& cp : norm.warp.control_points) {
            Json p = Json::object();
            p["id"] = cp.id;
            p["src_x"] = cp.src_x;
            p["src_y"] = cp.src_y;
            p["dst_x"] = cp.dst_x;
            p["dst_y"] = cp.dst_y;
            points.push_back(std::move(p));
        }
        warp["control_points"] = std::move(points);
        doc["warp"] = std::move(warp);
        return doc.dump(2) + "\n";
    } catch (const std::exception& e) {
        return core::unexpected(make_error(ErrorCode::ParseError, "failed to serialise gsr2 JSON",
                                           e.what()));
    }
}

Result<std::string> serialize_gsr_ini(const SpatialReferenceSidecar& sidecar) {
    auto normalized = normalize_sidecar(sidecar);
    if (!normalized) return core::unexpected(normalized.error());
    const SpatialReferenceSidecar& norm = normalized.value();

    // Prefer single-line ESRI WKT1 for legacy Golden Software compatibility;
    // fall back to the (whitespace-collapsed) canonical WKT2.
    std::string wkt = norm.crs_wkt1_esri;
    if (wkt.empty()) wkt = collapse_pretty_wkt(norm.crs_wkt2);
    for (char& c : wkt) {
        if (c == '\r' || c == '\n') c = ' ';
    }

    std::string name = norm.name;
    for (char& c : name) {
        if (c == '\r' || c == '\n') c = ' ';
    }

    const std::string method = norm.warp.method.empty() ? std::string("Affine") : norm.warp.method;
    for (const SidecarControlPoint& cp : norm.warp.control_points) {
        if (!std::isfinite(cp.src_x) || !std::isfinite(cp.src_y) || !std::isfinite(cp.dst_x) ||
            !std::isfinite(cp.dst_y)) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "non-finite control point coordinate",
                                               cp.id));
        }
    }

    std::string out;
    out += "[Coordinate System]\n";
    if (!name.empty()) out += "Name=" + name + "\n";
    if (norm.epsg) out += "EPSG=" + std::to_string(*norm.epsg) + "\n";
    out += "LinearUnits=" + (norm.linear_units.empty() ? std::string("meter") : norm.linear_units) + "\n";
    out += "WKT=" + wkt + "\n";
    out += "[Warp]\n";
    out += "Method=" + method + "\n";
    for (const SidecarControlPoint& cp : norm.warp.control_points) {
        std::string id = cp.id;
        for (char& c : id) {
            if (c == ',' || c == '\r' || c == '\n') c = '_';
        }
        out += "ControlPoint=" + id + "," + format_double(cp.src_x) + "," + format_double(cp.src_y) +
               "," + format_double(cp.dst_x) + "," + format_double(cp.dst_y) + "\n";
    }
    return out;
}

Result<std::string> serialize_sidecar(const SpatialReferenceSidecar& sidecar, SidecarFormat format) {
    switch (format) {
        case SidecarFormat::Wkt:          return serialize_wkt(sidecar);
        case SidecarFormat::EsriPrj:      return serialize_prj(sidecar);
        case SidecarFormat::AuxXml:       return serialize_aux_xml(sidecar);
        case SidecarFormat::Gsr2Json:     return serialize_gsr2_json(sidecar);
        case SidecarFormat::GsrLegacyIni: return serialize_gsr_ini(sidecar);
    }
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat, "unknown sidecar format"));
}

// =============================================================================
//  Parsers
// =============================================================================
Result<SpatialReferenceSidecar> parse_prj(std::string_view text) {
    return parse_wkt(text);
}

Result<SpatialReferenceSidecar> parse_wkt_file_text(std::string_view text) {
    return parse_wkt(text);
}

Result<SpatialReferenceSidecar> parse_aux_xml(std::string_view xml_in) {
    std::string xml(xml_in);
    if (strip_bom(xml)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 XML sidecars are not supported"));
    }
    if (xml.find('<') == std::string::npos) {
        return core::unexpected(make_error(ErrorCode::ParseError, "not an XML document"));
    }
    const std::string lower = to_lower(xml);
    std::size_t pos = 0;
    while (true) {
        // Look for elements named "srs" (GDAL PAM) case-insensitively.
        const std::size_t lt = lower.find("<srs", pos);
        if (lt == std::string::npos) break;
        const std::size_t after = lt + 4;
        const bool boundary = after >= lower.size() || is_ascii_space(lower[after]) || lower[after] == '>' ||
                              lower[after] == '/';
        if (!boundary) {
            pos = after;
            continue;
        }
        const std::size_t gt = lower.find('>', lt);
        if (gt == std::string::npos) {
            return core::unexpected(make_error(ErrorCode::ParseError, "malformed <SRS> element"));
        }
        if (gt > lt && lower[gt - 1] == '/') {
            return core::unexpected(make_error(ErrorCode::ParseError, "empty <SRS> element"));
        }
        const std::size_t close = lower.find("</srs", gt + 1);
        if (close == std::string::npos) {
            return core::unexpected(make_error(ErrorCode::ParseError, "unterminated <SRS> element"));
        }
        const std::string_view content = std::string_view(xml).substr(gt + 1, close - (gt + 1));
        const std::string wkt = trim_copy(xml_decode(content));
        if (wkt.empty()) {
            return core::unexpected(make_error(ErrorCode::ParseError, "empty <SRS> element"));
        }
        return parse_wkt(wkt);
    }
    return core::unexpected(make_error(ErrorCode::ParseError, "no <SRS> element found in aux.xml"));
}

Result<SpatialReferenceSidecar> parse_gsr2_json(std::string_view json_text) {
    auto doc_r = parse_json_document(json_text);
    if (!doc_r) return core::unexpected(doc_r.error());
    const Json& doc = doc_r.value();
    if (!doc.is_object()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "gsr2 JSON root must be an object"));
    }

    // "format"
    const auto fmt = doc.find("format");
    if (fmt == doc.end()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "gsr2 JSON is missing \"format\""));
    }
    if (!fmt->is_string()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "\"format\" must be a string"));
    }
    const std::string fmt_value = to_lower(fmt->get<std::string>());
    if (fmt_value != "gsr2") {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "unsupported sidecar format tag", fmt_value));
    }

    // "version"
    const auto ver = doc.find("version");
    if (ver == doc.end()) {
        return core::unexpected(make_error(ErrorCode::ParseError, "gsr2 JSON is missing \"version\""));
    }
    if (!ver->is_number_integer()) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "\"version\" must be an integer"));
    }
    const std::int64_t version = ver->get<std::int64_t>();
    if (version < 1 || version > 2) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "unsupported gsr2 version", std::to_string(version)));
    }

    // CRS text (crs_wkt2 / crs_wkt / wkt).
    std::optional<std::string> crs_text;
    for (const char* key : {"crs_wkt2", "crs_wkt", "wkt"}) {
        const auto it = doc.find(key);
        if (it == doc.end() || it->is_null()) continue;
        if (!it->is_string()) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               std::string("\"") + key + "\" must be a string"));
        }
        crs_text = it->get<std::string>();
        break;
    }

    // Declared "epsg".
    std::optional<std::int32_t> declared_epsg;
    const auto epsg_it = doc.find("epsg");
    if (epsg_it != doc.end() && !epsg_it->is_null()) {
        if (epsg_it->is_number_integer()) {
            const std::int64_t code = epsg_it->get<std::int64_t>();
            if (code <= 0 || code > 99'999'999) {
                return core::unexpected(
                    make_error(ErrorCode::InvalidArgument, "EPSG code out of range"));
            }
            declared_epsg = static_cast<std::int32_t>(code);
        } else if (epsg_it->is_string()) {
            auto code = parse_epsg_text(epsg_it->get<std::string>());
            if (!code) return core::unexpected(code.error());
            declared_epsg = code.value();
        } else {
            return core::unexpected(
                make_error(ErrorCode::ParseError, "\"epsg\" must be an integer or a string"));
        }
    }

    // "linear_units" (informational; validated for type only).
    const auto units_it = doc.find("linear_units");
    if (units_it != doc.end() && !units_it->is_null() && !units_it->is_string()) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "\"linear_units\" must be a string"));
    }

    // "warp"
    SidecarWarp warp;
    const auto warp_it = doc.find("warp");
    if (warp_it != doc.end() && !warp_it->is_null()) {
        if (!warp_it->is_object()) {
            return core::unexpected(make_error(ErrorCode::ParseError, "\"warp\" must be an object"));
        }
        const auto method_it = warp_it->find("method");
        if (method_it != warp_it->end() && !method_it->is_null()) {
            if (!method_it->is_string()) {
                return core::unexpected(
                    make_error(ErrorCode::ParseError, "\"warp.method\" must be a string"));
            }
            warp.method = method_it->get<std::string>();
        }
        const auto cps_it = warp_it->find("control_points");
        if (cps_it != warp_it->end() && !cps_it->is_null()) {
            if (!cps_it->is_array()) {
                return core::unexpected(
                    make_error(ErrorCode::ParseError, "\"warp.control_points\" must be an array"));
            }
            for (const Json& item : *cps_it) {
                if (!item.is_object()) {
                    return core::unexpected(make_error(ErrorCode::ParseError,
                                                       "control point entries must be objects"));
                }
                SidecarControlPoint cp;
                const auto id_it = item.find("id");
                if (id_it != item.end() && !id_it->is_null()) {
                    if (!id_it->is_string()) {
                        return core::unexpected(
                            make_error(ErrorCode::ParseError, "control point \"id\" must be a string"));
                    }
                    cp.id = id_it->get<std::string>();
                }
                const auto read_coord = [&item](const char* key, double& out) -> bool {
                    const auto c = item.find(key);
                    if (c == item.end() || !c->is_number()) return false;
                    const double v = c->get<double>();
                    if (!std::isfinite(v)) return false;
                    out = v;
                    return true;
                };
                if (!read_coord("src_x", cp.src_x) || !read_coord("src_y", cp.src_y) ||
                    !read_coord("dst_x", cp.dst_x) || !read_coord("dst_y", cp.dst_y)) {
                    return core::unexpected(make_error(
                        ErrorCode::ParseError,
                        "control point requires finite numeric src_x, src_y, dst_x, dst_y",
                        cp.id));
                }
                warp.control_points.push_back(std::move(cp));
            }
        }
    }
    if (warp.method.empty()) warp.method = "Affine";

    // Build the CRS.
    Result<SpatialReferenceSidecar> normalized =
        crs_text ? parse_wkt(*crs_text)
                 : (declared_epsg ? sidecar_from_epsg(*declared_epsg)
                                  : core::unexpected(make_error(ErrorCode::ParseError,
                                                                "gsr2 JSON has no CRS definition")));
    if (!normalized) {
        if (!crs_text && !declared_epsg) {
            return core::unexpected(make_error(ErrorCode::ParseError,
                                               "gsr2 JSON has no CRS definition",
                                               "expected crs_wkt2 or epsg"));
        }
        return core::unexpected(normalized.error());
    }
    SpatialReferenceSidecar sidecar = std::move(normalized.value());
    sidecar.warp = std::move(warp);

    // Metadata consistency: a declared "epsg" must match the CRS.
    if (declared_epsg) {
        if (sidecar.epsg) {
            if (*sidecar.epsg != *declared_epsg) {
                return core::unexpected(make_error(
                    ErrorCode::CrsMismatch, "gsr2 \"epsg\" does not match the CRS",
                    "declared EPSG:" + std::to_string(*declared_epsg) + " vs CRS EPSG:" +
                        std::to_string(*sidecar.epsg)));
            }
        } else {
            auto by_epsg = sidecar_from_epsg(*declared_epsg);
            if (!by_epsg) return core::unexpected(by_epsg.error());
            CtxPtr ctx = make_proj_context();
            bool equivalent = false;
            if (ctx) {
                std::string ta = sidecar.crs_wkt2;
                std::string tb = by_epsg.value().crs_wkt2;
                PjPtr pa(proj_create_from_wkt(ctx.get(), ta.c_str(), nullptr, nullptr, nullptr));
                PjPtr pb(proj_create_from_wkt(ctx.get(), tb.c_str(), nullptr, nullptr, nullptr));
                equivalent = pa && pb &&
                             proj_is_equivalent_to(pa.get(), pb.get(),
                                                   PJ_COMP_EQUIVALENT_EXCEPT_AXIS_ORDER_GEOGCRS) != 0;
            }
            if (!equivalent) {
                return core::unexpected(make_error(
                    ErrorCode::CrsMismatch, "gsr2 \"epsg\" does not match the CRS",
                    "declared EPSG:" + std::to_string(*declared_epsg)));
            }
            SidecarWarp saved_warp = std::move(sidecar.warp);
            sidecar = std::move(by_epsg.value());
            sidecar.warp = std::move(saved_warp);
        }
    }
    return sidecar;
}

Result<SpatialReferenceSidecar> parse_gsr_ini(std::string_view ini_in) {
    std::string text(ini_in);
    if (strip_bom(text)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 INI sidecars are not supported"));
    }
    std::vector<std::string> lines;
    {
        std::size_t start = 0;
        while (start <= text.size()) {
            std::size_t nl = text.find('\n', start);
            if (nl == std::string::npos) nl = text.size();
            std::string_view line(text.data() + start, nl - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            lines.emplace_back(trim_view(line));
            if (nl == text.size()) break;
            start = nl + 1;
        }
    }

    std::string section;
    std::string v_wkt2, v_wkt, v_proj, v_epsg, v_method;
    bool saw_any_key = false;
    std::vector<SidecarControlPoint> cps;

    const auto normalize_key = [](std::string_view k) {
        std::string out;
        for (char c : k) {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (uc == ' ' || uc == '\t' || uc == '_' || uc == '-') continue;
            out.push_back(uc >= 'A' && uc <= 'Z' ? static_cast<char>(uc - 'A' + 'a') : static_cast<char>(uc));
        }
        return out;
    };
    const auto normalize_section = [](std::string_view s) {
        std::string out;
        for (char c : s) {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (uc == ' ' || uc == '\t' || uc == '_' || uc == '-') continue;
            out.push_back(uc >= 'A' && uc <= 'Z' ? static_cast<char>(uc - 'A' + 'a') : static_cast<char>(uc));
        }
        return out;
    };
    const auto unquote = [](std::string_view v) {
        v = trim_view(v);
        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') ||
                              (v.front() == '\'' && v.back() == '\''))) {
            v.remove_prefix(1);
            v.remove_suffix(1);
        }
        return std::string(v);
    };

    const auto parse_control_point = [](const std::string& value) -> Result<SidecarControlPoint> {
        std::vector<std::string_view> fields;
        const std::string_view v = trim_view(value);
        if (v.find(',') != std::string_view::npos) {
            std::size_t start = 0;
            while (true) {
                const std::size_t comma = v.find(',', start);
                if (comma == std::string_view::npos) {
                    fields.push_back(v.substr(start));
                    break;
                }
                fields.push_back(v.substr(start, comma - start));
                start = comma + 1;
            }
        } else {
            std::size_t i = 0;
            while (i < v.size()) {
                while (i < v.size() && is_ascii_space(v[i])) ++i;
                const std::size_t b = i;
                while (i < v.size() && !is_ascii_space(v[i])) ++i;
                if (i > b) fields.push_back(v.substr(b, i - b));
            }
        }
        if (fields.size() != 5) {
            return core::unexpected(make_error(
                ErrorCode::ParseError,
                "control point must be id,src_x,src_y,dst_x,dst_y", value));
        }
        SidecarControlPoint cp;
        cp.id = trim_copy(fields[0]);
        if (!parse_double_strict(fields[1], cp.src_x) || !parse_double_strict(fields[2], cp.src_y) ||
            !parse_double_strict(fields[3], cp.dst_x) || !parse_double_strict(fields[4], cp.dst_y)) {
            return core::unexpected(make_error(
                ErrorCode::ParseError, "control point coordinates must be finite numbers", value));
        }
        return cp;
    };

    const auto bracket_delta = [](std::string_view s) {
        int delta = 0;
        bool in_quotes = false;
        for (char c : s) {
            if (c == '"') {
                in_quotes = !in_quotes;
            } else if (!in_quotes) {
                if (c == '[') ++delta;
                else if (c == ']') --delta;
            }
        }
        return delta;
    };

    std::string* active_wkt = nullptr;
    int active_bracket_depth = 0;

    for (const std::string& raw_line : lines) {
        if (active_wkt != nullptr && active_bracket_depth > 0) {
            if (raw_line.empty()) continue;
            active_wkt->push_back('\n');
            active_wkt->append(raw_line);
            active_bracket_depth += bracket_delta(raw_line);
            if (active_bracket_depth <= 0) {
                active_wkt = nullptr;
                active_bracket_depth = 0;
            }
            continue;
        }
        if (raw_line.empty()) continue;
        if (raw_line.front() == ';' || raw_line.front() == '#') continue;
        if (raw_line.front() == '[') {
            const std::size_t close = raw_line.find(']');
            if (close == std::string::npos) {
                return core::unexpected(
                    make_error(ErrorCode::ParseError, "malformed INI section header", raw_line));
            }
            section = normalize_section(std::string_view(raw_line).substr(1, close - 1));
            continue;
        }
        const std::size_t eq = raw_line.find('=');
        if (eq == std::string::npos) {
            return core::unexpected(
                make_error(ErrorCode::ParseError, "malformed INI line (missing '=')", raw_line));
        }
        const std::string key = normalize_key(std::string_view(raw_line).substr(0, eq));
        const std::string value_raw = std::string(trim_view(std::string_view(raw_line).substr(eq + 1)));
        if (key.empty()) {
            return core::unexpected(
                make_error(ErrorCode::ParseError, "malformed INI line (empty key)", raw_line));
        }
        saw_any_key = true;

        if (key == "wkt" || key == "crswkt" || key == "crs") {
            v_wkt = unquote(value_raw);
            active_bracket_depth = bracket_delta(v_wkt);
            active_wkt = active_bracket_depth > 0 ? &v_wkt : nullptr;
        } else if (key == "crswkt2" || key == "wkt2") {
            v_wkt2 = unquote(value_raw);
            active_bracket_depth = bracket_delta(v_wkt2);
            active_wkt = active_bracket_depth > 0 ? &v_wkt2 : nullptr;
        } else if (key == "proj" || key == "proj4" || key == "projstring") {
            v_proj = unquote(value_raw);
        } else if (key == "epsg") {
            v_epsg = unquote(value_raw);
        } else if (key == "name") {
            // informational only
        } else if (key == "linearunits" || key == "units") {
            // informational only
        } else if (key == "warpmethod") {
            v_method = unquote(value_raw);
        } else if (key == "method" && (section.empty() || section.find("warp") != std::string::npos)) {
            v_method = unquote(value_raw);
        } else if (key == "controlpoint" || key == "controlpoints" || key == "gcp") {
            auto cp = parse_control_point(value_raw);
            if (!cp) return core::unexpected(cp.error());
            cps.push_back(std::move(cp.value()));
        }
        // Other keys (Datum, Units=..., Projection, ...) are ignored.
    }

    if (!saw_any_key) {
        return core::unexpected(make_error(ErrorCode::ParseError, "not an INI sidecar (no key=value lines)"));
    }

    Result<SpatialReferenceSidecar> parsed = core::unexpected(
        make_error(ErrorCode::ParseError, "INI sidecar has no CRS definition",
                   "expected WKT=, CRS_WKT2=, PROJ= or EPSG="));
    if (!v_wkt2.empty()) {
        parsed = parse_wkt(v_wkt2);
    } else if (!v_wkt.empty()) {
        parsed = parse_wkt(v_wkt);
    } else if (!v_proj.empty()) {
        parsed = sidecar_from_proj_string(v_proj);
    } else if (!v_epsg.empty()) {
        auto code = parse_epsg_text(v_epsg);
        if (!code) return core::unexpected(code.error());
        parsed = sidecar_from_epsg(code.value());
    }
    if (!parsed) return core::unexpected(parsed.error());

    SpatialReferenceSidecar sidecar = std::move(parsed.value());
    sidecar.warp.method = v_method.empty() ? std::string("Affine") : v_method;
    sidecar.warp.control_points = std::move(cps);
    return sidecar;
}

Result<SpatialReferenceSidecar> parse_gsr(std::string_view text_in) {
    std::string text(text_in);
    if (strip_bom(text)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 sidecars are not supported"));
    }
    const std::string_view t = trim_view(text);
    if (t.empty()) {
        return core::unexpected(make_error(ErrorCode::InvalidArgument, "empty .gsr sidecar"));
    }
    if (t.front() == '{') return parse_gsr2_json(text);
    if (t.front() == '<') {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "XML content is not a .gsr/.gsr2 sidecar"));
    }
    return parse_gsr_ini(text);
}

Result<SpatialReferenceSidecar> parse_sidecar_text(std::string_view text, SidecarFormat format) {
    switch (format) {
        case SidecarFormat::Wkt:          return parse_wkt_file_text(text);
        case SidecarFormat::EsriPrj:      return parse_prj(text);
        case SidecarFormat::AuxXml:       return parse_aux_xml(text);
        case SidecarFormat::Gsr2Json:     return parse_gsr2_json(text);
        case SidecarFormat::GsrLegacyIni: return parse_gsr_ini(text);
    }
    return core::unexpected(make_error(ErrorCode::UnsupportedFormat, "unknown sidecar format"));
}

// =============================================================================
//  File I/O
// =============================================================================
Result<SpatialReferenceSidecar> read_sidecar(const std::filesystem::path& path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec || !exists) {
        return core::unexpected(
            make_error(ErrorCode::FileNotFound, "sidecar file not found", path.string()));
    }
    if (std::filesystem::is_directory(path, ec) && !ec) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "sidecar path is a directory", path.string()));
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return core::unexpected(
            make_error(ErrorCode::FileNotFound, "cannot open sidecar file", path.string()));
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "failed to read sidecar file", path.string()));
    }
    if (strip_bom(text)) {
        return core::unexpected(
            make_error(ErrorCode::ParseError, "UTF-16/32 sidecar encoding is not supported",
                       path.string()));
    }

    std::optional<SidecarFormat> format = sidecar_format_from_path(path);
    if (!format) {
        // Content autodetection for unknown extensions.
        const std::string_view t = trim_view(text);
        if (t.empty()) {
            return core::unexpected(
                make_error(ErrorCode::InvalidArgument, "empty sidecar file", path.string()));
        }
        if (t.front() == '{') format = SidecarFormat::Gsr2Json;
        else if (t.front() == '<') format = SidecarFormat::AuxXml;
        else if (t.front() == '[') format = SidecarFormat::GsrLegacyIni;
        else format = SidecarFormat::Wkt;
    }

    switch (*format) {
        case SidecarFormat::Gsr2Json:
        case SidecarFormat::GsrLegacyIni:
            // .gsr/.gsr2 containers may hold either JSON or legacy INI text.
            return parse_gsr(text);
        default:
            return parse_sidecar_text(text, *format);
    }
}

Result<void> write_sidecar(const std::filesystem::path& path, const SpatialReferenceSidecar& sidecar) {
    const std::optional<SidecarFormat> format = sidecar_format_from_path(path);
    if (!format) {
        return core::unexpected(make_error(ErrorCode::UnsupportedFormat,
                                           "unrecognised sidecar file extension", path.string()));
    }
    if (!sidecar.has_crs()) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "sidecar has no CRS definition", path.string()));
    }
    auto text = serialize_sidecar(sidecar, *format);
    if (!text) return core::unexpected(text.error());

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return core::unexpected(make_error(ErrorCode::InvalidArgument,
                                               "cannot create parent directory for sidecar",
                                               path.string()));
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "cannot open sidecar file for writing", path.string()));
    }
    const std::string& data = text.value();
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.flush();
    if (!out) {
        return core::unexpected(
            make_error(ErrorCode::InvalidArgument, "failed to write sidecar file", path.string()));
    }
    return ok_result();
}

}  // namespace gs::crs
