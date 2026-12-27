// =============================================================================
//  gs_io/excel_codec.cpp — Non-destructive Excel (.XLSX / .XLS / .XLSM) codec
//  (Task T-030, WS-03, Spec Ch. 3)
// =============================================================================

#include "excel_codec.hpp"
#include "gs_io_internal.hpp"

#include "../../gs_mathtext/src/datetime_format.hpp"

#ifndef GS_IO_HAS_LIBZIP
#define GS_IO_HAS_LIBZIP 0
#endif

#if GS_IO_HAS_LIBZIP
#include <zip.h>
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <span>
#include <string_view>
#include <system_error>
#include "gs/core/charconv.hpp"

namespace gs::io {

using gs::core::ErrorCode;
using gs::core::Result;

namespace {

// Typed error helper: gs::core::Expected<T, Error> is implicitly constructible
// from gs::core::Error, so a function returning Error converts to any Result<T>.
[[nodiscard]] inline gs::core::Error fail(gs::core::ErrorCode code,
                                          std::string message,
                                          std::string detail = {}) {
    return gs::core::make_error(code, std::move(message), std::move(detail));
}
[[nodiscard]] inline gs::core::Error fail(gs::core::Error e) { return e; }

constexpr const char* kXmlDecl = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
constexpr const char* kMainNs = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
constexpr const char* kRelNs = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr const char* kPkgRelNs = "http://schemas.openxmlformats.org/package/2006/relationships";

// --- small utilities ---------------------------------------------------------

[[nodiscard]] std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string format_double(double v) {
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, res.ptr);
}

[[nodiscard]] std::string xml_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n' && c != '\r') {
                    // XML 1.0 forbids control characters; drop them.
                } else {
                    out.push_back(c);
                }
        }
    }
    return out;
}

[[nodiscard]] std::string xml_unescape(std::string_view s) {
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
            if (ok && cp <= 0x10FFFF) {
                if (cp < 0x80) {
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
            }
        } else {
            out.push_back('&');
            continue;
        }
        i = semi;
    }
    return out;
}

// --- lightweight XML tag scanner ---------------------------------------------

struct XmlAttr {
    std::string name;
    std::string value;
};

struct XmlTag {
    std::string name;         ///< Qualified name as written, e.g. "c" or "x:c".
    std::vector<XmlAttr> attrs;
    bool self_closing{false};
    std::size_t start{0};     ///< Offset of '<'
    std::size_t end{0};       ///< Offset one past '>'
};

[[nodiscard]] std::optional<XmlAttr> find_attr(const std::vector<XmlAttr>& attrs, std::string_view name) {
    for (const auto& a : attrs) {
        if (a.name == name) return a;
    }
    // Also try without namespace prefix on both sides.
    const auto local = [](std::string_view s) {
        const auto pos = s.rfind(':');
        return pos == std::string_view::npos ? s : s.substr(pos + 1);
    };
    for (const auto& a : attrs) {
        if (local(a.name) == local(name)) {
            // Only match by local name when the attribute itself is unprefixed.
            if (a.name.find(':') == std::string::npos) return a;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::string local_name(std::string_view qname) {
    const auto pos = qname.rfind(':');
    return std::string(pos == std::string_view::npos ? qname : qname.substr(pos + 1));
}

/// Parse the next element start tag at or after `pos`. Skips comments, PIs,
/// doctypes and CDATA sections. Returns nullopt at end of input.
[[nodiscard]] std::optional<XmlTag> next_start_tag(std::string_view xml, std::size_t& pos) {
    while (pos < xml.size()) {
        const std::size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) { pos = xml.size(); return std::nullopt; }
        pos = lt;
        if (xml.compare(lt, 4, "<!--") == 0) {
            const std::size_t e = xml.find("-->", lt + 4);
            if (e == std::string_view::npos) { pos = xml.size(); return std::nullopt; }
            pos = e + 3;
            continue;
        }
        if (xml.compare(lt, 9, "<![CDATA[") == 0) {
            const std::size_t e = xml.find("]]>", lt + 9);
            if (e == std::string_view::npos) { pos = xml.size(); return std::nullopt; }
            pos = e + 3;
            continue;
        }
        if (xml.compare(lt, 2, "<?") == 0) {
            const std::size_t e = xml.find("?>", lt + 2);
            if (e == std::string_view::npos) { pos = xml.size(); return std::nullopt; }
            pos = e + 2;
            continue;
        }
        if (xml.compare(lt, 2, "<!") == 0) {
            const std::size_t e = xml.find('>', lt + 2);
            if (e == std::string_view::npos) { pos = xml.size(); return std::nullopt; }
            pos = e + 1;
            continue;
        }
        if (lt + 1 >= xml.size() || xml[lt + 1] == '/' || xml[lt + 1] == '>' ||
            std::isspace(static_cast<unsigned char>(xml[lt + 1]))) {
            pos = lt + 1;
            continue;
        }

        // Element start tag.
        std::size_t i = lt + 1;
        std::size_t name_end = i;
        while (name_end < xml.size() && !std::isspace(static_cast<unsigned char>(xml[name_end])) &&
               xml[name_end] != '>' && xml[name_end] != '/') {
            ++name_end;
        }
        XmlTag tag;
        tag.name.assign(xml.substr(i, name_end - i));
        tag.start = lt;
        i = name_end;
        // Scan attributes until '>' or '/>'.
        bool done = false;
        while (i < xml.size() && !done) {
            while (i < xml.size() && std::isspace(static_cast<unsigned char>(xml[i]))) ++i;
            if (i >= xml.size()) break;
            if (xml[i] == '>') {
                tag.self_closing = false;
                tag.end = i + 1;
                done = true;
                break;
            }
            if (xml[i] == '/') {
                if (i + 1 < xml.size() && xml[i + 1] == '>') {
                    tag.self_closing = true;
                    tag.end = i + 2;
                    done = true;
                    break;
                }
                ++i;
                continue;
            }
            const std::size_t an = i;
            while (i < xml.size() && !std::isspace(static_cast<unsigned char>(xml[i])) &&
                   xml[i] != '=' && xml[i] != '>' && xml[i] != '/') {
                ++i;
            }
            std::string attr_name(xml.substr(an, i - an));
            while (i < xml.size() && std::isspace(static_cast<unsigned char>(xml[i]))) ++i;
            std::string attr_value;
            if (i < xml.size() && xml[i] == '=') {
                ++i;
                while (i < xml.size() && std::isspace(static_cast<unsigned char>(xml[i]))) ++i;
                if (i < xml.size() && (xml[i] == '"' || xml[i] == '\'')) {
                    const char q = xml[i++];
                    const std::size_t vs = i;
                    while (i < xml.size() && xml[i] != q) ++i;
                    attr_value = xml_unescape(xml.substr(vs, i - vs));
                    if (i < xml.size()) ++i;
                } else {
                    const std::size_t vs = i;
                    while (i < xml.size() && !std::isspace(static_cast<unsigned char>(xml[i])) &&
                           xml[i] != '>' && xml[i] != '/') {
                        ++i;
                    }
                    attr_value = std::string(xml.substr(vs, i - vs));
                }
            }
            if (!attr_name.empty()) tag.attrs.push_back(XmlAttr{std::move(attr_name), std::move(attr_value)});
        }
        if (!done) {
            pos = xml.size();
            return std::nullopt;
        }
        pos = tag.end;
        return tag;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> find_close_tag(
    std::string_view xml, std::size_t from, std::string_view local) {
    std::size_t s = from;
    while (s < xml.size()) {
        const std::size_t lt = xml.find('<', s);
        if (lt == std::string_view::npos || lt + 1 >= xml.size()) return std::nullopt;
        if (xml[lt + 1] == '/') {
            const std::size_t gt = xml.find('>', lt);
            if (gt == std::string_view::npos) return std::nullopt;
            std::string_view nm = xml.substr(lt + 2, gt - lt - 2);
            while (!nm.empty() && std::isspace(static_cast<unsigned char>(nm.back()))) {
                nm.remove_suffix(1);
            }
            if (local_name(nm) == local) return std::pair{lt, gt + 1};
            s = gt + 1;
        } else {
            s = lt + 1;
        }
    }
    return std::nullopt;
}

/// Concatenate all <t> element texts inside a rich-text / inline-string fragment.
[[nodiscard]] std::string collect_t_text(std::string_view xml) {
    std::string out;
    std::size_t pos = 0;
    while (true) {
        const auto tag = next_start_tag(xml, pos);
        if (!tag) break;
        if (local_name(tag->name) != "t" || tag->self_closing) continue;
        const auto close = find_close_tag(xml, tag->end, "t");
        if (!close) {
            out += xml_unescape(xml.substr(tag->end));
            break;
        }
        out += xml_unescape(xml.substr(tag->end, close->first - tag->end));
        pos = close->second;
    }
    return out;
}

/// Extract the raw text of the first <v> child inside a cell fragment.
[[nodiscard]] std::string extract_v_text(std::string_view inner, bool* found = nullptr) {
    if (found) *found = false;
    std::size_t pos = 0;
    while (true) {
        const auto tag = next_start_tag(inner, pos);
        if (!tag) break;
        if (local_name(tag->name) != "v") continue;
        if (found) *found = true;
        if (tag->self_closing) return std::string();
        const auto close = find_close_tag(inner, tag->end, "v");
        if (!close) return std::string(inner.substr(tag->end));
        return std::string(inner.substr(tag->end, close->first - tag->end));
    }
    return std::string();
}

// --- A1 cell references ------------------------------------------------------

[[nodiscard]] std::string col_letters(uint32_t col) {
    std::string s;
    uint32_t n = col + 1;
    while (n > 0) {
        const uint32_t rem = (n - 1) % 26;
        s.insert(s.begin(), static_cast<char>('A' + rem));
        n = (n - 1) / 26;
    }
    return s;
}

// --- zip helpers -------------------------------------------------------------

#if GS_IO_HAS_LIBZIP
[[nodiscard]] std::string zip_error_message(zip_t* za) {
    if (!za) return "invalid zip archive";
    const zip_error_t* ze = zip_get_error(za);
    const char* msg = ze ? zip_error_strerror(const_cast<zip_error_t*>(ze)) : "unknown zip error";
    return msg ? std::string(msg) : std::string("unknown zip error");
}

[[nodiscard]] Result<std::string> zip_read_entry(zip_t* za, const std::string& name) {
    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat(za, name.c_str(), 0, &st) != 0) {
        return gs::core::make_error(ErrorCode::ParseError, "Excel part not found: " + name,
                                    zip_error_message(za));
    }
    // The ZIP header size is attacker-controlled: cap it per entry and never
    // allocate it blindly; the buffer grows with the bytes actually inflated.
    const std::uint64_t cap = detail::zip_entry_byte_cap();
    if (st.size > cap || st.size > static_cast<zip_uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return gs::core::make_error(ErrorCode::OutOfMemory,
                                    "Excel part exceeds the per-entry size limit: " + name,
                                    std::to_string(st.size) + " > " + std::to_string(cap));
    }
    zip_file_t* zf = zip_fopen(za, name.c_str(), 0);
    if (!zf) {
        return gs::core::make_error(ErrorCode::ParseError, "cannot open Excel part: " + name,
                                    zip_error_message(za));
    }
    std::string data;
    zip_uint64_t total = 0;
    try {
        data.resize(static_cast<std::size_t>(std::min<zip_uint64_t>(st.size, detail::kZipInitialReserve)));
        while (total < st.size) {
            if (total == data.size()) {
                data.resize(static_cast<std::size_t>(
                    std::min<zip_uint64_t>(st.size, std::max<zip_uint64_t>(total * 2, 4096))));
            }
            const zip_int64_t n = zip_fread(zf, data.data() + total, data.size() - total);
            if (n <= 0) break;
            total += static_cast<zip_uint64_t>(n);
        }
    } catch (const std::bad_alloc&) {
        zip_fclose(zf);
        return gs::core::make_error(ErrorCode::OutOfMemory, "out of memory reading Excel part: " + name);
    }
    zip_fclose(zf);
    data.resize(static_cast<std::size_t>(total));
    return data;
}

[[nodiscard]] bool zip_has_entry(zip_t* za, const std::string& name) {
    zip_stat_t st;
    zip_stat_init(&st);
    return zip_stat(za, name.c_str(), 0, &st) == 0;
}

/// Add or replace an entry with a Deflate-compressed buffer.
[[nodiscard]] Result<void> zip_put_entry(zip_t* za, const std::string& name, const std::string& data) {
    char* buf = static_cast<char*>(std::malloc(data.size() ? data.size() : 1));
    if (!buf) {
        return fail(ErrorCode::OutOfMemory, "out of memory writing Excel part " + name);
    }
    if (!data.empty()) std::memcpy(buf, data.data(), data.size());
    zip_source_t* src = zip_source_buffer(za, buf, data.size(), 1);
    if (!src) {
        std::free(buf);
        return fail(ErrorCode::ParseError, "cannot create zip source for " + name,
                                         zip_error_message(za));
    }
    const zip_int64_t idx = zip_name_locate(za, name.c_str(), 0);
    zip_int64_t rc = 0;
    if (idx >= 0) {
        rc = zip_file_replace(za, static_cast<zip_uint64_t>(idx), src, 0);
    } else {
        rc = zip_file_add(za, name.c_str(), src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
    }
    if (rc < 0) {
        zip_source_free(src);
        return fail(ErrorCode::ParseError, "cannot write Excel part " + name,
                                         zip_error_message(za));
    }
    return gs::core::ok_result();
}
#endif  // GS_IO_HAS_LIBZIP

// --- styles.xml: date format detection ---------------------------------------

struct StyleInfo {
    std::vector<uint32_t> xf_num_fmt;   ///< index == cellXfs xf index
    std::map<uint32_t, std::string> custom_fmts;
    uint32_t date_style_index{0};       ///< 0 if none found
    bool date_style_known{false};
};

[[nodiscard]] bool is_builtin_date_fmt(uint32_t id) noexcept {
    switch (id) {
        case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22:
        case 27: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36:
        case 45: case 46: case 47:
        case 50: case 51: case 52: case 53: case 54: case 55: case 56: case 57: case 58:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool format_code_is_date(std::string_view code) {
    bool in_quotes = false;
    bool in_bracket = false;
    bool escaped = false;
    for (std::size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        if (escaped) { escaped = false; continue; }
        if (c == '\\' || c == '_' || c == '*') { escaped = true; continue; }
        if (c == '"') { in_quotes = !in_quotes; continue; }
        if (in_quotes) continue;
        if (c == '[') { in_bracket = true; continue; }
        if (c == ']') { in_bracket = false; continue; }
        if (in_bracket) continue;
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lc == 'y' || lc == 'd' || lc == 'h' || lc == 's') return true;
        if (lc == 'm') {
            // Month/minute tokens are dates; 'm' after ':' could be minutes but still date/time.
            return true;
        }
    }
    return false;
}

[[nodiscard]] StyleInfo parse_styles(std::string_view xml) {
    StyleInfo info;
    std::size_t pos = 0;
    bool parsed_cell_xfs = false;
    while (true) {
        const auto tag = next_start_tag(xml, pos);
        if (!tag) break;
        const std::string ln = local_name(tag->name);
        if (ln == "numFmt") {
            const auto id_a = find_attr(tag->attrs, "numFmtId");
            const auto code_a = find_attr(tag->attrs, "formatCode");
            if (id_a && code_a) {
                uint32_t id = 0;
                const auto& s = id_a->value;
                gs::core::from_chars(s.data(), s.data() + s.size(), id);
                info.custom_fmts[id] = code_a->value;
            }
        } else if (ln == "cellXfs" && !parsed_cell_xfs) {
            parsed_cell_xfs = true;
            if (!tag->self_closing) {
                // Iterate <xf> children strictly bounded by </cellXfs>.
                const auto close = find_close_tag(xml, tag->end, "cellXfs");
                const std::size_t end_limit = close ? close->first : xml.size();
                const std::string_view body = xml.substr(tag->end, end_limit - tag->end);
                std::size_t p2 = 0;
                while (true) {
                    const auto xf = next_start_tag(body, p2);
                    if (!xf) break;
                    const std::string xln = local_name(xf->name);
                    if (xln == "xf") {
                        uint32_t fmt = 0;
                        if (const auto a = find_attr(xf->attrs, "numFmtId")) {
                            const auto& s = a->value;
                            gs::core::from_chars(s.data(), s.data() + s.size(), fmt);
                        }
                        info.xf_num_fmt.push_back(fmt);
                    }
                }
                pos = close ? close->second : xml.size();
            }
        }
    }
    // Locate the first date-styled xf.
    for (std::size_t i = 0; i < info.xf_num_fmt.size(); ++i) {
        const uint32_t fmt = info.xf_num_fmt[i];
        bool is_date = is_builtin_date_fmt(fmt);
        if (!is_date) {
            const auto it = info.custom_fmts.find(fmt);
            if (it != info.custom_fmts.end()) is_date = format_code_is_date(it->second);
        }
        if (is_date) {
            info.date_style_index = static_cast<uint32_t>(i);
            info.date_style_known = true;
            break;
        }
    }
    return info;
}

[[nodiscard]] bool style_is_date(const StyleInfo& styles, uint32_t style_idx) {
    if (style_idx >= styles.xf_num_fmt.size()) return false;
    const uint32_t fmt = styles.xf_num_fmt[style_idx];
    if (is_builtin_date_fmt(fmt)) return true;
    const auto it = styles.custom_fmts.find(fmt);
    if (it != styles.custom_fmts.end()) return format_code_is_date(it->second);
    return false;
}

// --- workbook relationship resolution ----------------------------------------

struct WorkbookInfo {
    std::vector<ExcelSheetInfo> sheets;
    bool date1904{false};
};

[[nodiscard]] std::string resolve_target(std::string_view base_dir, std::string_view target) {
    std::string t(target);
    if (t.empty()) return t;
    if (t.front() == '/') {
        // Absolute package path.
        std::string out = t.substr(1);
        return out;
    }
    std::string full = std::string(base_dir) + t;
    // Normalise ".." and "." segments.
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < full.size()) {
        std::size_t j = full.find('/', i);
        if (j == std::string::npos) j = full.size();
        const std::string seg = full.substr(i, j - i);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        i = j + 1;
    }
    std::string out;
    for (std::size_t k = 0; k < parts.size(); ++k) {
        if (k) out.push_back('/');
        out += parts[k];
    }
    return out;
}

[[maybe_unused]] std::string rels_path_for(std::string_view part) {
    const std::size_t slash = part.rfind('/');
    std::string dir = slash == std::string_view::npos ? std::string() : std::string(part.substr(0, slash + 1));
    std::string file = slash == std::string_view::npos ? std::string(part) : std::string(part.substr(slash + 1));
    return dir + "_rels/" + file + ".rels";
}

#if GS_IO_HAS_LIBZIP
[[nodiscard]] Result<WorkbookInfo> parse_workbook(zip_t* za) {
    auto wb = zip_read_entry(za, "xl/workbook.xml");
    if (!wb) return fail(wb.error());

    WorkbookInfo info;
    struct SheetRef {
        std::string name;
        std::string rid;
        bool hidden{false};
    };
    std::vector<SheetRef> sheet_refs;

    {
        std::size_t pos = 0;
        while (true) {
            const auto tag = next_start_tag(*wb, pos);
            if (!tag) break;
            const std::string ln = local_name(tag->name);
            if (ln == "workbookPr") {
                if (const auto a = find_attr(tag->attrs, "date1904")) {
                    info.date1904 = (a->value == "1" || iequals(a->value, "true"));
                }
            } else if (ln == "sheet") {
                const auto name_a = find_attr(tag->attrs, "name");
                const auto id_a = find_attr(tag->attrs, "r:id");
                std::string rid = id_a ? id_a->value : std::string();
                if (rid.empty()) {
                    if (const auto alt = find_attr(tag->attrs, "id")) rid = alt->value;
                }
                bool hidden = false;
                if (const auto st_a = find_attr(tag->attrs, "state")) {
                    hidden = iequals(st_a->value, "hidden") || iequals(st_a->value, "veryHidden");
                }
                sheet_refs.push_back(SheetRef{name_a ? name_a->value : std::string(),
                                              std::move(rid), hidden});
            }
        }
    }

    if (sheet_refs.empty()) {
        return gs::core::make_error(ErrorCode::ParseError, "Excel workbook has no sheets");
    }

    std::map<std::string, std::string> rel_targets;
    if (auto rels = zip_read_entry(za, "xl/_rels/workbook.xml.rels")) {
        std::size_t pos = 0;
        while (true) {
            const auto tag = next_start_tag(*rels, pos);
            if (!tag) break;
            if (local_name(tag->name) != "Relationship") continue;
            const auto id_a = find_attr(tag->attrs, "Id");
            const auto tgt_a = find_attr(tag->attrs, "Target");
            if (id_a && tgt_a) rel_targets[id_a->value] = tgt_a->value;
        }
    }

    uint32_t idx = 0;
    for (const auto& sr : sheet_refs) {
        ExcelSheetInfo si;
        si.name = sr.name;
        si.index = idx++;
        si.rel_id = sr.rid;
        si.hidden = sr.hidden;
        const auto it = rel_targets.find(sr.rid);
        if (it != rel_targets.end()) {
            si.part_path = resolve_target("xl/", it->second);
        } else {
            si.part_path = "xl/worksheets/sheet" + std::to_string(si.index + 1) + ".xml";
        }
        if (!zip_has_entry(za, si.part_path)) {
            // Fallback convention.
            const std::string alt = "xl/worksheets/sheet" + std::to_string(si.index + 1) + ".xml";
            if (zip_has_entry(za, alt)) si.part_path = alt;
        }
        info.sheets.push_back(std::move(si));
    }
    return info;
}
#endif  // GS_IO_HAS_LIBZIP

// --- shared strings -----------------------------------------------------------

[[nodiscard]] std::vector<std::string> parse_shared_strings(std::string_view xml) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (true) {
        const auto tag = next_start_tag(xml, pos);
        if (!tag) break;
        if (local_name(tag->name) != "si") continue;
        if (tag->self_closing) {
            out.emplace_back();
            continue;
        }
        const auto close = find_close_tag(xml, tag->end, "si");
        if (!close) {
            out.push_back(collect_t_text(xml.substr(tag->end)));
            break;
        }
        out.push_back(collect_t_text(xml.substr(tag->end, close->first - tag->end)));
        pos = close->second;
    }
    return out;
}

// --- date detection via mathtext ---------------------------------------------

[[nodiscard]] std::optional<double> serial_from_iso(std::string_view s) {
    if (auto parsed = gs::mathtext::parse_datetime(s)) return parsed;
    return std::nullopt;
}

// --- worksheet reader ---------------------------------------------------------

struct ParsedSheet {
    std::vector<std::vector<TabularCell>> rows;
    std::size_t max_cols{0};
};

[[nodiscard]] std::optional<uint32_t> parse_u32(std::string_view s) {
    uint32_t v = 0;
    const auto r = gs::core::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

[[nodiscard]] std::optional<double> parse_double(std::string_view s) {
    if (s.empty()) return std::nullopt;
    double v = 0.0;
    const auto r = gs::core::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec == std::errc{} && r.ptr == s.data() + s.size()) return v;
    // to_chars/from_chars do not accept leading '+'; tolerate it.
    if (s.front() == '+') {
        const auto r2 = gs::core::from_chars(s.data() + 1, s.data() + s.size(), v);
        if (r2.ec == std::errc{} && r2.ptr == s.data() + s.size()) return v;
    }
    return std::nullopt;
}

[[nodiscard]] Result<ParsedSheet> parse_sheet_xml(std::string_view xml,
                                                  const std::vector<std::string>& shared,
                                                  const StyleInfo& styles,
                                                  bool detect_dates,
                                                  bool date1904) {
    ParsedSheet sheet;
    std::size_t pos = 0;
    bool in_row = false;
    uint32_t cur_row = 0;
    uint32_t cur_col = 0;
    std::vector<TabularCell> cur_cells;
    std::size_t cur_row_max_col = 0;
    // Dense-table budget (see detail::dense_cells_plausible): cells allocated
    // so far (each row is as wide as its last used column) against the value
    // cells actually present in the XML.
    std::uint64_t allocated_cells = 0;
    std::uint64_t value_cells = 0;
    bool too_sparse = false;

    auto finish_row = [&]() {
        if (!in_row) return;
        if (cur_row >= 1'048'576u) {
            // Excel hard limit; ignore out-of-range rows.
            in_row = false;
            cur_cells.clear();
            return;
        }
        for (const auto& c : cur_cells) {
            if (!c.is_blank()) ++value_cells;
        }
        const std::size_t have =
            cur_row < sheet.rows.size() ? sheet.rows[cur_row].size() : std::size_t{0};
        if (cur_cells.size() > have) allocated_cells += cur_cells.size() - have;
        if (!detail::dense_cells_plausible(allocated_cells, value_cells)) {
            // e.g. a million rows that each hold one value in column XFD.
            too_sparse = true;
            in_row = false;
            cur_cells.clear();
            return;
        }
        if (sheet.rows.size() <= cur_row) sheet.rows.resize(cur_row + 1);
        if (sheet.rows[cur_row].size() < cur_cells.size()) sheet.rows[cur_row].resize(cur_cells.size());
        for (std::size_t c = 0; c < cur_cells.size(); ++c) {
            sheet.rows[cur_row][c] = std::move(cur_cells[c]);
        }
        cur_row_max_col = std::max(cur_row_max_col, cur_cells.size());
        sheet.max_cols = std::max(sheet.max_cols, cur_row_max_col);
        in_row = false;
        cur_cells.clear();
    };

    // Bound parsing to <sheetData>...</sheetData> when present so trailing
    // worksheet sections (e.g. <extLst>) cannot bleed into the last row.
    std::string_view sheet_body = xml;
    {
        std::size_t sd_pos = 0;
        while (true) {
            const auto tag = next_start_tag(xml, sd_pos);
            if (!tag) break;
            if (local_name(tag->name) == "sheetData") {
                if (tag->self_closing) return sheet;
                const auto close = find_close_tag(xml, tag->end, "sheetData");
                const std::size_t end_limit = close ? close->first : xml.size();
                sheet_body = xml.substr(tag->end, end_limit - tag->end);
                break;
            }
        }
    }

    while (true) {
        const auto tag = next_start_tag(sheet_body, pos);
        if (!tag) break;
        const std::string ln = local_name(tag->name);

        if (ln == "row") {
            finish_row();
            in_row = true;
            cur_col = 0;
            cur_row = 0;
            if (const auto a = find_attr(tag->attrs, "r")) {
                const uint32_t one_based = parse_u32(a->value).value_or(1);
                cur_row = one_based > 0 ? one_based - 1 : 0;
            } else {
                // Rows without r= are consecutive.
                cur_row = static_cast<uint32_t>(sheet.rows.size());
            }
            cur_cells.clear();
            cur_row_max_col = 0;
            if (tag->self_closing) {
                finish_row();
                continue;
            }

            // Scan <c> elements strictly bounded by </row>.
            const auto row_close = find_close_tag(sheet_body, tag->end, "row");
            const std::size_t row_limit = row_close ? row_close->first : sheet_body.size();
            const std::string_view row_body = sheet_body.substr(tag->end, row_limit - tag->end);
            std::size_t cpos = 0;
            while (true) {
                const auto ctag = next_start_tag(row_body, cpos);
                if (!ctag) break;
                if (local_name(ctag->name) != "c") continue;

                uint32_t col = cur_col;
                if (const auto a = find_attr(ctag->attrs, "r")) {
                    if (auto rc = excel_parse_cell_ref(a->value)) col = rc->second;
                }
                cur_col = col + 1;
                if (col >= 16'384u) continue;
                uint32_t style_idx = 0;
                if (const auto a = find_attr(ctag->attrs, "s")) {
                    style_idx = parse_u32(a->value).value_or(0);
                }
                std::string cell_type;
                if (const auto a = find_attr(ctag->attrs, "t")) cell_type = to_lower_ascii(a->value);

                std::string inner;
                if (!ctag->self_closing) {
                    const std::size_t after = ctag->end;
                    if (const auto close = find_close_tag(row_body, after, "c")) {
                        inner.assign(row_body.substr(after, close->first - after));
                        cpos = close->second;
                    } else {
                        inner.assign(row_body.substr(after));
                        cpos = row_body.size();
                    }
                }

                TabularCell cell;
                if (cell_type == "s") {
                    const std::string vtext = extract_v_text(inner);
                    const uint32_t sidx = parse_u32(vtext).value_or(0xFFFFFFFFu);
                    if (sidx < shared.size()) cell = TabularCell::from_text(shared[sidx]);
                } else if (cell_type == "inlinestr") {
                    cell = TabularCell::from_text(collect_t_text(inner));
                } else if (cell_type == "str") {
                    cell = TabularCell::from_text(xml_unescape(extract_v_text(inner)));
                } else if (cell_type == "b") {
                    cell = TabularCell::from_number(extract_v_text(inner) == "1" ? 1.0 : 0.0);
                } else if (cell_type == "e") {
                    cell = TabularCell::from_text(extract_v_text(inner));
                } else if (cell_type == "d") {
                    // ISO-8601 dates already encode the absolute calendar date;
                    // do not add the 1904 serial epoch offset.
                    const std::string vtext = extract_v_text(inner);
                    if (auto serial = serial_from_iso(vtext)) {
                        cell = TabularCell::from_datetime(*serial);
                    } else {
                        cell = TabularCell::from_text(vtext);
                    }
                } else {
                    // Numeric (default) or n.
                    bool had_v = false;
                    const std::string vtext = extract_v_text(inner, &had_v);
                    if (had_v && !vtext.empty()) {
                        if (auto num = parse_double(vtext)) {
                            if (detect_dates && style_is_date(styles, style_idx)) {
                                double adj = *num;
                                if (date1904) adj += 1462.0;
                                cell = TabularCell::from_datetime(adj);
                            } else {
                                cell = TabularCell::from_number(*num);
                            }
                        } else {
                            cell = TabularCell::from_text(vtext);
                        }
                    }
                }

                if (col + 1 > cur_cells.size()) cur_cells.resize(col + 1);
                cur_cells[col] = std::move(cell);
                cur_row_max_col = std::max(cur_row_max_col, cur_cells.size());
            }
            finish_row();
            if (too_sparse) break;
            pos = row_close ? row_close->second : sheet_body.size();
        }
    }
    finish_row();
    if (too_sparse) {
        return detail::sparse_table_error("XLSX", sheet.rows.size(), sheet.max_cols, value_cells);
    }

    // Trim trailing empty rows and columns.
    while (!sheet.rows.empty()) {
        auto& r = sheet.rows.back();
        bool all_blank = true;
        for (const auto& c : r) {
            if (!c.is_blank()) { all_blank = false; break; }
        }
        if (!all_blank) break;
        sheet.rows.pop_back();
    }
    std::size_t real_max_cols = 0;
    for (const auto& r : sheet.rows) {
        std::size_t w = r.size();
        while (w > 0 && r[w - 1].is_blank()) --w;
        real_max_cols = std::max(real_max_cols, w);
    }
    sheet.max_cols = real_max_cols;
    // Every row is padded to the widest one below: up to 1,048,576 x 16,384
    // cells. Refuse when that rectangle is huge and nearly empty (a single
    // value at XFD1048576 would otherwise cost ~800 GB).
    if (!detail::dense_table_plausible(sheet.rows.size(), real_max_cols, value_cells)) {
        return detail::sparse_table_error("XLSX", sheet.rows.size(), real_max_cols, value_cells);
    }
    for (auto& r : sheet.rows) r.resize(real_max_cols);
    return sheet;
}

// --- writer ------------------------------------------------------------------

[[nodiscard]] std::string cell_to_sheet_xml(uint32_t row, uint32_t col, const TabularCell& cell,
                                            std::optional<uint32_t> style) {
    const std::string ref = col_letters(col) + std::to_string(row + 1);
    std::string attrs = " r=\"" + ref + "\"";
    if (style) attrs += " s=\"" + std::to_string(*style) + "\"";
    switch (cell.type) {
        case TabularCellType::Blank:
            return "<c" + attrs + "/>";
        case TabularCellType::Number:
            if (!std::isfinite(cell.number)) return "<c" + attrs + "/>";
            return "<c" + attrs + "><v>" + format_double(cell.number) + "</v></c>";
        case TabularCellType::DateTime:
            if (!std::isfinite(cell.number)) return "<c" + attrs + "/>";
            return "<c" + attrs + "><v>" + format_double(cell.number) + "</v></c>";
        case TabularCellType::Text:
            return "<c" + attrs + " t=\"inlineStr\"><is><t xml:space=\"preserve\">" +
                   xml_escape(cell.text) + "</t></is></c>";
    }
    return "<c" + attrs + "/>";
}

[[nodiscard]] std::string build_sheet_xml(const TabularTable& table, bool first_row_headers) {
    std::string sheet_data;
    uint32_t out_row = 0;

    auto emit_row = [&](const std::vector<TabularCell>& cells) {
        // Trim trailing blanks.
        std::size_t n = cells.size();
        while (n > 0 && cells[n - 1].is_blank()) --n;
        if (n == 0) { ++out_row; return; }
        sheet_data += "<row r=\"" + std::to_string(out_row + 1) + "\">";
        for (std::size_t c = 0; c < n; ++c) {
            const auto& cell = cells[c];
            if (cell.is_blank()) continue;
            if (cell.is_datetime()) {
                sheet_data += cell_to_sheet_xml(out_row, static_cast<uint32_t>(c), cell, 1u);
            } else {
                sheet_data += cell_to_sheet_xml(out_row, static_cast<uint32_t>(c), cell, std::nullopt);
            }
        }
        sheet_data += "</row>";
        ++out_row;
    };

    if (first_row_headers && !table.headers.empty()) {
        std::vector<TabularCell> hdr;
        hdr.reserve(table.headers.size());
        for (const auto& h : table.headers) hdr.push_back(TabularCell::from_text(h));
        emit_row(hdr);
    }
    for (const auto& r : table.rows) emit_row(r);

    return std::string(kXmlDecl) +
           "<worksheet xmlns=\"" + kMainNs + "\">"
           "<sheetData>" + sheet_data + "</sheetData></worksheet>";
}

[[nodiscard]] std::string build_styles_xml() {
    return std::string(kXmlDecl) +
           "<styleSheet xmlns=\"" + kMainNs + "\">"
           "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
           "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
           "<fill><patternFill patternType=\"gray125\"/></fill></fills>"
           "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
           "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
           "<cellXfs count=\"2\">"
           "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
           "<xf numFmtId=\"14\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
           "</cellXfs>"
           "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
           "</styleSheet>";
}

// --- non-destructive sheet editing --------------------------------------------

struct SheetRow {
    uint32_t row_index{0};
    std::string open_tag;              ///< e.g. "<row r=\"1\" spans=\"1:3\">"
    std::vector<std::string> cells;    ///< raw <c> elements, in source order
    std::vector<uint32_t> cell_cols;   ///< column index per cell
    bool had_cells{false};
};

struct SheetEditor {
    std::string prefix;              ///< Everything before the first <row> inside sheetData.
    std::vector<SheetRow> rows;
    std::string suffix;              ///< Everything from </sheetData> onward (inclusive).
    std::string row_tag;             ///< Qualified row tag, e.g. "row" or "x:row".
    std::string cell_tag;            ///< Qualified cell tag.
    std::string ns_prefix;           ///< e.g. "" or "x:"
};

[[nodiscard]] bool parse_sheet_for_edit(std::string_view xml, SheetEditor& ed) {
    // Locate <sheetData ...> (possibly prefixed, possibly self-closing).
    std::size_t pos = 0;
    std::optional<XmlTag> sd;
    while (true) {
        const auto tag = next_start_tag(xml, pos);
        if (!tag) return false;
        if (local_name(tag->name) == "sheetData") { sd = tag; break; }
    }
    const std::string ln = sd->name;
    const std::size_t colon = ln.rfind(':');
    ed.ns_prefix = colon == std::string::npos ? std::string() : ln.substr(0, colon + 1);
    ed.row_tag = ed.ns_prefix + "row";
    ed.cell_tag = ed.ns_prefix + "c";
    ed.rows.clear();

    if (sd->self_closing) {
        // <sheetData/> or <sheetData .../> : rewrite to an explicit open/close pair.
        ed.prefix = std::string(xml.substr(0, sd->start)) + "<" + ln;
        // Copy attributes from the self-closing tag (drop the trailing "/").
        const std::size_t slash = xml.rfind('/', sd->end - 1);
        const std::size_t after_name = sd->start + 1 + ln.size();
        if (slash != std::string_view::npos && slash > after_name) {
            std::string_view attrs = xml.substr(after_name, slash - after_name);
            while (!attrs.empty() && std::isspace(static_cast<unsigned char>(attrs.back()))) {
                attrs.remove_suffix(1);
            }
            if (!attrs.empty()) ed.prefix.append(attrs);
        }
        ed.prefix += ">";
        ed.suffix = "</" + ln + ">" + std::string(xml.substr(sd->end));
        return true;
    }

    ed.prefix = std::string(xml.substr(0, sd->end));

    // Find the closing </sheetData>.
    std::size_t scan = sd->end;
    std::size_t close_pos = std::string_view::npos;
    std::size_t close_end = std::string_view::npos;
    while (true) {
        const std::size_t lt = xml.find('<', scan);
        if (lt == std::string_view::npos) break;
        if (lt + 1 < xml.size() && xml[lt + 1] == '/') {
            const std::size_t gt = xml.find('>', lt);
            if (gt == std::string_view::npos) break;
            const std::string_view nm = xml.substr(lt + 2, gt - lt - 2);
            if (local_name(nm) == "sheetData") {
                close_pos = lt;
                close_end = gt + 1;
                break;
            }
            scan = gt + 1;
        } else {
            scan = lt + 1;
        }
    }
    if (close_pos == std::string_view::npos) return false;

    // Parse rows between sd->end and close_pos.
    const std::string_view body = xml.substr(sd->end, close_pos - sd->end);
    std::size_t bp = 0;
    while (true) {
        const auto tag = next_start_tag(body, bp);
        if (!tag) break;
        if (local_name(tag->name) != "row") continue;
        if (body[tag->start + 1] == '/') continue;  // closing tag (we skip content via end offsets)

        SheetRow row;
        if (const auto a = find_attr(tag->attrs, "r")) {
            row.row_index = parse_u32(a->value).value_or(0);
            if (row.row_index > 0) --row.row_index;
        } else {
            row.row_index = ed.rows.empty() ? 0 : ed.rows.back().row_index + 1;
        }
        if (!tag->self_closing) {
            row.open_tag = std::string(body.substr(tag->start, tag->end - tag->start));
        } else {
            row.open_tag = std::string(body.substr(tag->start, tag->end - tag->start));
            // Convert "<row .../>" to "<row ...>".
            if (row.open_tag.size() >= 2 && row.open_tag[row.open_tag.size() - 2] == '/') {
                row.open_tag.erase(row.open_tag.size() - 2, 1);
            }
        }

        std::size_t row_end = tag->end;
        if (!tag->self_closing) {
            // Find matching </row>.
            std::size_t s2 = tag->end;
            while (true) {
                const std::size_t lt = body.find('<', s2);
                if (lt == std::string_view::npos) { row_end = body.size(); break; }
                if (lt + 1 < body.size() && body[lt + 1] == '/') {
                    const std::size_t gt = body.find('>', lt);
                    if (gt == std::string_view::npos) { row_end = body.size(); break; }
                    const std::string_view nm = body.substr(lt + 2, gt - lt - 2);
                    if (local_name(nm) == "row") { row_end = gt + 1; break; }
                    s2 = gt + 1;
                } else {
                    s2 = lt + 1;
                }
            }

            // Parse <c> elements inside the row.
            const std::string_view rbody = body.substr(tag->end, row_end - tag->end);
            std::size_t cp = 0;
            bool end_of_row = false;
            while (!end_of_row) {
                const auto ctag = next_start_tag(rbody, cp);
                if (!ctag) break;
                if (local_name(ctag->name) != "c") continue;
                if (rbody[ctag->start + 1] == '/') continue;
                std::size_t cell_end = ctag->end;
                if (!ctag->self_closing) {
                    std::size_t s3 = ctag->end;
                    while (true) {
                        const std::size_t lt = rbody.find('<', s3);
                        if (lt == std::string_view::npos) { cell_end = rbody.size(); break; }
                        if (lt + 1 < rbody.size() && rbody[lt + 1] == '/') {
                            const std::size_t gt = rbody.find('>', lt);
                            if (gt == std::string_view::npos) { cell_end = rbody.size(); break; }
                            const std::string_view nm = rbody.substr(lt + 2, gt - lt - 2);
                            if (local_name(nm) == "c") { cell_end = gt + 1; break; }
                            s3 = gt + 1;
                        } else {
                            s3 = lt + 1;
                        }
                    }
                }
                row.cells.emplace_back(rbody.substr(ctag->start, cell_end - ctag->start));
                uint32_t col = static_cast<uint32_t>(row.cells.size() - 1);
                if (const auto a = find_attr(ctag->attrs, "r")) {
                    if (auto rc = excel_parse_cell_ref(a->value)) col = rc->second;
                }
                row.cell_cols.push_back(col);
                cp = cell_end;
                (void)end_of_row;
            }
            // Rewrite open_tag to drop any trailing "/>" in case of odd forms.
            if (row.open_tag.size() >= 2 && row.open_tag[row.open_tag.size() - 2] == '/') {
                row.open_tag.erase(row.open_tag.size() - 2, 1);
            }
        }
        row.had_cells = !row.cells.empty();
        ed.rows.push_back(std::move(row));
        bp = row_end;
    }

    ed.suffix = std::string(xml.substr(close_pos, close_end - close_pos)) +
                std::string(xml.substr(close_end));
    return true;
}

[[nodiscard]] std::optional<uint32_t> style_attr_of(const std::string& cell_xml) {
    // Parse just the opening tag.
    std::string_view sv = cell_xml;
    std::size_t pos = 0;
    const auto tag = next_start_tag(sv, pos);
    if (!tag) return std::nullopt;
    if (const auto a = find_attr(tag->attrs, "s")) {
        if (auto v = parse_u32(a->value)) return v;
    }
    return std::nullopt;
}

void apply_cell_edit(SheetEditor& ed, const ExcelCellEdit& edit, uint32_t date_style_idx) {
    const std::string ref = col_letters(edit.col) + std::to_string(edit.row + 1);

    // Locate or create the row.
    auto row_it = std::find_if(ed.rows.begin(), ed.rows.end(),
                               [&](const SheetRow& r) { return r.row_index == edit.row; });
    if (row_it == ed.rows.end()) {
        if (edit.cell.is_blank()) return;  // Nothing to do for blanking a missing cell.
        SheetRow nr;
        nr.row_index = edit.row;
        nr.open_tag = "<" + ed.row_tag + " r=\"" + std::to_string(edit.row + 1) + "\">";
        // Insert in sorted row order.
        auto ins = std::find_if(ed.rows.begin(), ed.rows.end(),
                                [&](const SheetRow& r) { return r.row_index > edit.row; });
        row_it = ed.rows.insert(ins, std::move(nr));
    }

    // Locate the cell within the row.
    auto cell_it = std::find(row_it->cell_cols.begin(), row_it->cell_cols.end(), edit.col);
    std::optional<uint32_t> existing_style;
    if (cell_it != row_it->cell_cols.end()) {
        const std::size_t idx = static_cast<std::size_t>(cell_it - row_it->cell_cols.begin());
        existing_style = style_attr_of(row_it->cells[idx]);
    }

    if (edit.cell.is_blank()) {
        if (cell_it == row_it->cell_cols.end()) return;
        const std::size_t idx = static_cast<std::size_t>(cell_it - row_it->cell_cols.begin());
        if (existing_style) {
            // Keep the styled blank cell so formatting is preserved.
            row_it->cells[idx] = "<" + ed.cell_tag + " r=\"" + ref + "\" s=\"" +
                                 std::to_string(*existing_style) + "\"/>";
        } else {
            row_it->cells.erase(row_it->cells.begin() + static_cast<std::ptrdiff_t>(idx));
            row_it->cell_cols.erase(row_it->cell_cols.begin() + static_cast<std::ptrdiff_t>(idx));
        }
        return;
    }

    std::optional<uint32_t> style = existing_style;
    if (edit.cell.is_datetime() && !style) {
        // Give newly created date cells the date style (if a date style is available).
        if (date_style_idx != 0) style = date_style_idx;
    }
    std::string xml = cell_to_sheet_xml(edit.row, edit.col, edit.cell, style);
    // Replace prefix tag name with the sheet's qualified cell tag when needed.
    if (ed.cell_tag != "c") {
        // cell_to_sheet_xml emits "<c ..."; adjust for prefix.
        xml = "<" + ed.cell_tag + xml.substr(2);
    }
    if (cell_it == row_it->cell_cols.end()) {
        // Insert sorted by column.
        auto pos_it = std::find_if(row_it->cell_cols.begin(), row_it->cell_cols.end(),
                                   [&](uint32_t c) { return c > edit.col; });
        const std::size_t idx = static_cast<std::size_t>(pos_it - row_it->cell_cols.begin());
        row_it->cell_cols.insert(pos_it, edit.col);
        row_it->cells.insert(row_it->cells.begin() + static_cast<std::ptrdiff_t>(idx), std::move(xml));
    } else {
        const std::size_t idx = static_cast<std::size_t>(cell_it - row_it->cell_cols.begin());
        row_it->cells[idx] = std::move(xml);
    }
    row_it->had_cells = true;
}

[[nodiscard]] std::string serialize_sheet(const SheetEditor& ed) {
    std::string out;
    out.reserve(ed.prefix.size() + ed.suffix.size() + ed.rows.size() * 64);
    out += ed.prefix;
    for (const auto& row : ed.rows) {
        if (row.cells.empty()) {
            // Preserve the original row only if it had cells before (now all removed)
            // or emit a self-closing row to stay minimal.
            out += row.open_tag;
            out += "</" + ed.row_tag + ">";
            continue;
        }
        out += row.open_tag;
        for (const auto& c : row.cells) out += c;
        out += "</" + ed.row_tag + ">";
    }
    out += ed.suffix;
    return out;
}

[[nodiscard]] std::optional<ExcelFormat> format_from_string(std::string ext) {
    ext = to_lower_ascii(ext);
    if (ext == ".xlsx") return ExcelFormat::Xlsx;
    if (ext == ".xlsm") return ExcelFormat::Xlsm;
    if (ext == ".xls") return ExcelFormat::Xls;
    if (ext == ".ods") return ExcelFormat::Ods;
    return std::nullopt;
}

// --- OpenDocument Spreadsheet (.ods) helpers ---------------------------------

/// Extract plain text from inside an ODS <table:table-cell> fragment by
/// concatenating <text:p> paragraphs (joined with '\n') and expanding
/// <text:s text:c="N"/>, <text:tab/>, and <text:line-break/>.
[[nodiscard]] std::string extract_ods_cell_text(std::string_view inner) {
    std::string out;
    std::size_t pos = 0;
    bool first_p = true;
    while (pos < inner.size()) {
        const auto tag = next_start_tag(inner, pos);
        if (!tag) break;
        if (local_name(tag->name) != "p") continue;
        if (!first_p) out.push_back('\n');
        first_p = false;
        if (tag->self_closing) continue;
        const auto close = find_close_tag(inner, tag->end, "p");
        const std::size_t pend = close ? close->first : inner.size();
        const std::string_view pbody = inner.substr(tag->end, pend - tag->end);

        std::size_t i = 0;
        while (i < pbody.size()) {
            const std::size_t lt = pbody.find('<', i);
            if (lt == std::string_view::npos) {
                out += xml_unescape(pbody.substr(i));
                break;
            }
            if (lt > i) {
                out += xml_unescape(pbody.substr(i, lt - i));
            }
            if (lt + 1 < pbody.size() && pbody[lt + 1] == '/') {
                const std::size_t gt = pbody.find('>', lt);
                if (gt == std::string_view::npos) break;
                i = gt + 1;
                continue;
            }
            std::size_t tpos = lt;
            const auto sub = next_start_tag(pbody, tpos);
            if (!sub) break;
            const std::string sln = local_name(sub->name);
            if (sln == "s") {
                uint32_t cnt = 1;
                if (const auto ca = find_attr(sub->attrs, "text:c")) {
                    cnt = parse_u32(ca->value).value_or(1);
                }
                out.append(std::min<uint32_t>(cnt, 4096u), ' ');
            } else if (sln == "tab") {
                out.push_back('\t');
            } else if (sln == "line-break") {
                out.push_back('\n');
            }
            i = tpos;
        }
        pos = close ? close->second : inner.size();
    }
    return out;
}

/// Find the closing tag matching an opened element at nesting depth 1.
[[nodiscard]] std::optional<std::pair<std::size_t, std::size_t>> find_matching_close_tag(
    std::string_view xml, std::size_t from, std::string_view local) {
    int depth = 1;
    std::size_t s = from;
    while (s < xml.size()) {
        const std::size_t lt = xml.find('<', s);
        if (lt == std::string_view::npos || lt + 1 >= xml.size()) return std::nullopt;
        if (xml.compare(lt, 4, "<!--") == 0) {
            const std::size_t e = xml.find("-->", lt + 4);
            if (e == std::string_view::npos) return std::nullopt;
            s = e + 3;
            continue;
        }
        if (xml[lt + 1] == '/') {
            const std::size_t gt = xml.find('>', lt);
            if (gt == std::string_view::npos) return std::nullopt;
            std::string_view nm = xml.substr(lt + 2, gt - lt - 2);
            while (!nm.empty() && std::isspace(static_cast<unsigned char>(nm.back()))) {
                nm.remove_suffix(1);
            }
            if (local_name(nm) == local) {
                --depth;
                if (depth == 0) return std::pair{lt, gt + 1};
            }
            s = gt + 1;
        } else if (xml[lt + 1] != '!' && xml[lt + 1] != '?') {
            std::size_t tpos = lt;
            const auto t = next_start_tag(xml, tpos);
            if (!t) return std::nullopt;
            if (!t->self_closing && local_name(t->name) == local) ++depth;
            s = tpos;
        } else {
            s = lt + 1;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::vector<ExcelSheetInfo> parse_ods_sheet_list(std::string_view content_xml) {
    std::vector<ExcelSheetInfo> out;
    std::size_t pos = 0;
    uint32_t idx = 0;
    while (true) {
        const auto tag = next_start_tag(content_xml, pos);
        if (!tag) break;
        if (local_name(tag->name) != "table") continue;
        ExcelSheetInfo si;
        si.index = idx++;
        si.part_path = "content.xml";
        if (const auto na = find_attr(tag->attrs, "table:name")) {
            si.name = na->value;
        } else {
            si.name = "Sheet" + std::to_string(si.index + 1);
        }
        out.push_back(std::move(si));
        if (!tag->self_closing) {
            if (const auto close = find_matching_close_tag(content_xml, tag->end, "table")) {
                pos = close->second;
            }
        }
    }
    return out;
}

[[nodiscard]] Result<ParsedSheet> parse_ods_table_xml(std::string_view content_xml,
                                                      const ExcelImportOptions& opts) {
    std::size_t pos = 0;
    uint32_t cur_idx = 0;
    std::optional<std::string_view> target_body;
    bool found_empty = false;

    while (true) {
        const auto tag = next_start_tag(content_xml, pos);
        if (!tag) break;
        if (local_name(tag->name) != "table") continue;
        std::string tname = "Sheet" + std::to_string(cur_idx + 1);
        if (const auto na = find_attr(tag->attrs, "table:name")) tname = na->value;

        std::size_t next_pos = tag->end;
        std::string_view tbody;
        if (!tag->self_closing) {
            const auto close = find_matching_close_tag(content_xml, tag->end, "table");
            if (close) {
                tbody = content_xml.substr(tag->end, close->first - tag->end);
                next_pos = close->second;
            } else {
                tbody = content_xml.substr(tag->end);
                next_pos = content_xml.size();
            }
        }

        const bool matches = !opts.sheet.empty() ? (tname == opts.sheet)
                                                 : (cur_idx == opts.sheet_index);
        if (matches) {
            if (tag->self_closing) found_empty = true;
            else target_body = tbody;
            break;
        }
        ++cur_idx;
        pos = next_pos;
    }

    if (found_empty) return ParsedSheet{};
    if (!target_body) {
        if (!opts.sheet.empty()) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "ODS worksheet not found: " + opts.sheet);
        }
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "ODS worksheet index out of range: " +
                                        std::to_string(opts.sheet_index));
    }

    ParsedSheet sheet;
    const std::string_view body = *target_body;
    std::size_t rpos = 0;
    std::size_t cur_row = 0;
    // Dense-table budget (see detail::dense_cells_plausible). ODS multiplies
    // cells through number-columns-repeated / number-rows-repeated, so the
    // cells materialised are weighed against the cell ELEMENTS in the XML
    // (each counted once): one element repeated 16,384 x 1,048,576 times is
    // 17 billion cells from a few hundred bytes.
    std::uint64_t allocated_cells = 0;
    std::uint64_t source_cells = 0;

    while (true) {
        const auto rtag = next_start_tag(body, rpos);
        if (!rtag) break;
        const std::string rln = local_name(rtag->name);
        if (rln != "table-row") continue;

        uint32_t row_repeat = 1;
        if (const auto ra = find_attr(rtag->attrs, "table:number-rows-repeated")) {
            row_repeat = std::max<uint32_t>(1u, parse_u32(ra->value).value_or(1u));
        }

        std::vector<TabularCell> cur_cells;
        if (!rtag->self_closing) {
            const auto rclose = find_matching_close_tag(body, rtag->end, "table-row");
            const std::size_t rlimit = rclose ? rclose->first : body.size();
            const std::string_view rbody = body.substr(rtag->end, rlimit - rtag->end);

            std::size_t cpos = 0;
            uint32_t cur_col = 0;
            while (true) {
                const auto ctag = next_start_tag(rbody, cpos);
                if (!ctag) break;
                const std::string cln = local_name(ctag->name);
                if (cln != "table-cell" && cln != "covered-table-cell") continue;

                uint32_t col_repeat = 1;
                if (const auto ca = find_attr(ctag->attrs, "table:number-columns-repeated")) {
                    col_repeat = std::max<uint32_t>(1u, parse_u32(ca->value).value_or(1u));
                }

                std::string_view cinner;
                if (!ctag->self_closing) {
                    const auto cclose = find_matching_close_tag(rbody, ctag->end, cln);
                    if (cclose) {
                        cinner = rbody.substr(ctag->end, cclose->first - ctag->end);
                        cpos = cclose->second;
                    } else {
                        cinner = rbody.substr(ctag->end);
                        cpos = rbody.size();
                    }
                }

                TabularCell cell;
                if (cln == "table-cell") {
                    std::string vtype;
                    if (const auto va = find_attr(ctag->attrs, "office:value-type")) {
                        vtype = to_lower_ascii(va->value);
                    }
                    if (vtype == "float" || vtype == "currency" || vtype == "percentage") {
                        if (const auto va = find_attr(ctag->attrs, "office:value")) {
                            if (auto num = parse_double(va->value)) {
                                cell = TabularCell::from_number(*num);
                            } else {
                                cell = TabularCell::from_text(va->value);
                            }
                        }
                    } else if (vtype == "date") {
                        std::string dv;
                        if (const auto da = find_attr(ctag->attrs, "office:date-value")) {
                            dv = da->value;
                        } else {
                            dv = extract_ods_cell_text(cinner);
                        }
                        if (opts.detect_dates) {
                            if (auto ser = serial_from_iso(dv)) {
                                cell = TabularCell::from_datetime(*ser);
                            } else if (!dv.empty()) {
                                cell = TabularCell::from_text(dv);
                            }
                        } else if (!dv.empty()) {
                            cell = TabularCell::from_text(dv);
                        }
                    } else if (vtype == "boolean") {
                        if (const auto ba = find_attr(ctag->attrs, "office:boolean-value")) {
                            cell = TabularCell::from_number(
                                (iequals(ba->value, "true") || ba->value == "1") ? 1.0 : 0.0);
                        }
                    } else if (vtype == "string" || !cinner.empty()) {
                        std::string txt = extract_ods_cell_text(cinner);
                        if (!txt.empty() || vtype == "string") {
                            cell = TabularCell::from_text(std::move(txt));
                        }
                    }
                }

                if (!cell.is_blank()) {
                    ++source_cells;
                    const uint32_t limit = std::min<uint32_t>(col_repeat, 16'384u);
                    if (cur_col < 16'384u) {
                        const uint32_t end_col = std::min<uint32_t>(cur_col + limit, 16'384u);
                        if (cur_cells.size() < end_col) cur_cells.resize(end_col);
                        for (uint32_t c = cur_col; c < end_col; ++c) {
                            cur_cells[c] = cell;
                        }
                    }
                }
                cur_col = (cur_col + col_repeat > 16'384u) ? 16'384u : (cur_col + col_repeat);
            }
            rpos = rclose ? rclose->second : body.size();
        }

        // Trim trailing blanks in cur_cells.
        while (!cur_cells.empty() && cur_cells.back().is_blank()) cur_cells.pop_back();

        if (!cur_cells.empty()) {
            const std::size_t cap_rows = (opts.max_rows > 0)
                                             ? (opts.max_rows + (opts.first_row_headers ? 1u : 0u))
                                             : 1'048'576u;
            const std::size_t count = std::min<std::size_t>(
                row_repeat, (cur_row < cap_rows) ? (cap_rows - cur_row) : 0u);
            if (count > 0) {
                allocated_cells += static_cast<std::uint64_t>(count) * cur_cells.size();
                if (!detail::dense_cells_plausible(allocated_cells, source_cells)) {
                    return detail::sparse_table_error(
                        "ODS", cur_row + count, std::max(sheet.max_cols, cur_cells.size()),
                        source_cells);
                }
                if (sheet.rows.size() < cur_row + count) sheet.rows.resize(cur_row + count);
                for (std::size_t k = 0; k < count; ++k) {
                    sheet.rows[cur_row + k] = cur_cells;
                }
                sheet.max_cols = std::max(sheet.max_cols, cur_cells.size());
            }
        }
        cur_row += row_repeat;
        if (cur_row >= 1'048'576u) break;
    }

    // Trim trailing empty rows and normalize width.
    while (!sheet.rows.empty()) {
        bool all_blank = true;
        for (const auto& c : sheet.rows.back()) {
            if (!c.is_blank()) { all_blank = false; break; }
        }
        if (!all_blank) break;
        sheet.rows.pop_back();
    }
    std::size_t real_max_cols = 0;
    for (const auto& r : sheet.rows) {
        std::size_t w = r.size();
        while (w > 0 && r[w - 1].is_blank()) --w;
        real_max_cols = std::max(real_max_cols, w);
    }
    sheet.max_cols = real_max_cols;
    // Padding every row to the widest one must stay within the same budget.
    if (!detail::dense_table_plausible(sheet.rows.size(), real_max_cols, source_cells)) {
        return detail::sparse_table_error("ODS", sheet.rows.size(), real_max_cols, source_cells);
    }
    for (auto& r : sheet.rows) r.resize(real_max_cols);
    return sheet;
}

[[nodiscard]] std::string format_ods_iso_date(double serial_days) {
    if (auto civil = gs::mathtext::serial_to_civil(serial_days)) {
        char buf[64];
        if (civil->hour == 0 && civil->minute == 0 && civil->second == 0) {
            std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u",
                          civil->year, civil->month, civil->day);
        } else {
            std::snprintf(buf, sizeof(buf), "%04d-%02u-%02uT%02u:%02u:%02u",
                          civil->year, civil->month, civil->day,
                          civil->hour, civil->minute, civil->second);
        }
        return std::string(buf);
    }
    return format_double(serial_days);
}

[[nodiscard]] std::string build_ods_content_xml(std::span<const ExcelNamedTable> sheets,
                                                bool first_row_headers) {
    std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<office:document-content "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
        "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
        "office:version=\"1.2\">"
        "<office:body><office:spreadsheet>";

    auto emit_row = [&](const std::vector<TabularCell>& cells) {
        std::size_t n = cells.size();
        while (n > 0 && cells[n - 1].is_blank()) --n;
        xml += "<table:table-row>";
        std::size_t c = 0;
        while (c < n) {
            if (cells[c].is_blank()) {
                std::size_t run = 1;
                while (c + run < n && cells[c + run].is_blank()) ++run;
                if (run == 1) {
                    xml += "<table:table-cell/>";
                } else {
                    xml += "<table:table-cell table:number-columns-repeated=\"" +
                           std::to_string(run) + "\"/>";
                }
                c += run;
                continue;
            }
            const auto& cell = cells[c];
            if (cell.is_number() && std::isfinite(cell.number)) {
                const std::string num_s = format_double(cell.number);
                xml += "<table:table-cell office:value-type=\"float\" office:value=\"" +
                       num_s + "\"><text:p>" + num_s + "</text:p></table:table-cell>";
            } else if (cell.is_datetime() && std::isfinite(cell.number)) {
                const std::string iso = format_ods_iso_date(cell.number);
                xml += "<table:table-cell office:value-type=\"date\" office:date-value=\"" +
                       iso + "\"><text:p>" + iso + "</text:p></table:table-cell>";
            } else if (cell.is_text()) {
                xml += "<table:table-cell office:value-type=\"string\">";
                std::size_t start = 0;
                while (true) {
                    const std::size_t nl = cell.text.find('\n', start);
                    const std::string_view line = (nl == std::string::npos)
                                                      ? std::string_view(cell.text).substr(start)
                                                      : std::string_view(cell.text).substr(start, nl - start);
                    xml += "<text:p>" + xml_escape(line) + "</text:p>";
                    if (nl == std::string::npos) break;
                    start = nl + 1;
                }
                xml += "</table:table-cell>";
            } else {
                xml += "<table:table-cell/>";
            }
            ++c;
        }
        xml += "</table:table-row>";
    };

    for (const auto& s : sheets) {
        xml += "<table:table table:name=\"" + xml_escape(s.name) + "\">";
        if (first_row_headers && !s.table.headers.empty()) {
            std::vector<TabularCell> hdr;
            hdr.reserve(s.table.headers.size());
            for (const auto& h : s.table.headers) hdr.push_back(TabularCell::from_text(h));
            emit_row(hdr);
        }
        for (const auto& r : s.table.rows) emit_row(r);
        xml += "</table:table>";
    }
    xml += "</office:spreadsheet></office:body></office:document-content>";
    return xml;
}

[[nodiscard]] Result<TabularTable> read_ods_impl(const std::filesystem::path& path,
                                                 const ExcelImportOptions& opts,
                                                 gs::core::JobContext* job) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)opts; (void)job;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for ODS import");
#else
    if (job && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "operation cancelled");
    }
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return gs::core::make_error(ErrorCode::FileNotFound, "ODS file not found: " + p);
    }
    int err = 0;
    zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return gs::core::make_error(ErrorCode::ParseError, "cannot open ODS archive: " + p, msg);
    }
    struct ZipGuard {
        zip_t* za;
        ~ZipGuard() { if (za) zip_close(za); }
    } guard{za};

    auto content = zip_read_entry(za, "content.xml");
    if (!content) return fail(content.error());
    auto parsed = parse_ods_table_xml(*content, opts);
    if (!parsed) return fail(parsed.error());

    TabularTable out;
    out.format = TabularFormat::Csv;
    if (opts.first_row_headers && !parsed->rows.empty()) {
        const auto& hdr = parsed->rows.front();
        out.headers.reserve(hdr.size());
        for (const auto& c : hdr) {
            if (c.is_text()) out.headers.push_back(c.text);
            else if (c.is_number() || c.is_datetime()) out.headers.push_back(format_double(c.number));
            else out.headers.push_back(std::string());
        }
        out.rows.assign(parsed->rows.begin() + 1, parsed->rows.end());
    } else {
        out.rows = std::move(parsed->rows);
    }
    if (opts.max_rows > 0 && out.rows.size() > opts.max_rows) out.rows.resize(opts.max_rows);
    if (job) job->report_progress(1.0, "done");
    return out;
#endif
}

[[nodiscard]] Result<std::string> read_legacy_xls(const std::filesystem::path& path) {
    std::FILE* f = nullptr;
    const std::string p = to_utf8(path);
    f = std::fopen(p.c_str(), "rb");
    if (!f) return gs::core::make_error(ErrorCode::FileNotFound, "cannot open .XLS file: " + p);
    std::string data;
    char buf[65536];
    while (true) {
        const std::size_t n = std::fread(buf, 1, sizeof(buf), f);
        data.append(buf, n);
        if (n < sizeof(buf)) break;
    }
    std::fclose(f);
    return data;
}

}  // namespace

// --- public: format helpers ---------------------------------------------------

ExcelFormat excel_format_from_path(const std::filesystem::path& path) {
    if (const auto f = format_from_string(to_utf8(path.extension()))) return *f;
    return ExcelFormat::Xlsx;
}

std::string_view excel_format_name(ExcelFormat fmt) noexcept {
    switch (fmt) {
        case ExcelFormat::Xlsx: return "xlsx";
        case ExcelFormat::Xlsm: return "xlsm";
        case ExcelFormat::Xls: return "xls";
        case ExcelFormat::Ods: return "ods";
    }
    return "xlsx";
}

std::string excel_cell_ref_name(uint32_t row, uint32_t col) {
    return col_letters(col) + std::to_string(row + 1);
}

Result<std::pair<uint32_t, uint32_t>> excel_parse_cell_ref(std::string_view a1) {
    while (!a1.empty() && (a1.front() == '$' || std::isspace(static_cast<unsigned char>(a1.front())))) {
        a1.remove_prefix(1);
    }
    uint32_t col = 0;
    bool any_letter = false;
    std::size_t i = 0;
    while (i < a1.size() && std::isalpha(static_cast<unsigned char>(a1[i]))) {
        const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(a1[i])));
        col = col * 26 + static_cast<uint32_t>(up - 'A' + 1);
        if (col > 16'384u) {
            return gs::core::make_error(ErrorCode::InvalidArgument, "cell reference out of range", std::string(a1));
        }
        any_letter = true;
        ++i;
    }
    if (!any_letter) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "invalid cell reference", std::string(a1));
    }
    if (i < a1.size() && a1[i] == '$') ++i;
    if (i >= a1.size()) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "cell reference missing row", std::string(a1));
    }
    uint32_t row_one = 0;
    const char* b = a1.data() + i;
    const char* e = a1.data() + a1.size();
    const auto r = gs::core::from_chars(b, e, row_one);
    if (r.ec != std::errc{} || r.ptr != e || row_one == 0 || row_one > 1'048'576u) {
        return gs::core::make_error(ErrorCode::InvalidArgument, "invalid cell reference row", std::string(a1));
    }
    return std::pair<uint32_t, uint32_t>{row_one - 1, col - 1};
}

// --- public: archive inspection ----------------------------------------------

Result<std::vector<ExcelSheetInfo>> excel_list_sheets(const std::filesystem::path& path,
                                                      gs::core::JobContext* job) try {
    if (job && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "operation cancelled");
    }
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return gs::core::make_error(ErrorCode::FileNotFound, "Excel file not found: " + p);
    }
    const ExcelFormat fmt = excel_format_from_path(path);
    if (fmt == ExcelFormat::Xls) {
        auto raw = read_legacy_xls(path);
        if (!raw) return fail(raw.error());
        std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(raw->data()), raw->size());
        auto bsheets = biff_list_sheets(bytes);
        if (!bsheets) return fail(bsheets.error());
        std::vector<ExcelSheetInfo> out;
        out.reserve(bsheets->size());
        for (const auto& bs : *bsheets) {
            ExcelSheetInfo si;
            si.name = bs.name;
            si.index = bs.index;
            si.hidden = bs.hidden;
            si.part_path = "Workbook";
            out.push_back(std::move(si));
        }
        return out;
    }
#if !GS_IO_HAS_LIBZIP
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for Excel inspection");
#else
    int err = 0;
    zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return gs::core::make_error(ErrorCode::ParseError, "cannot open Excel archive: " + p, msg);
    }
    // RAII: the archive is closed on every exit path, including a
    // std::bad_alloc caught by GS_IO_CATCH_ALLOC below.
    struct ZipGuard {
        zip_t* za;
        ~ZipGuard() { if (za) zip_close(za); }
    } guard{za};
    if (fmt == ExcelFormat::Ods) {
        auto content = zip_read_entry(za, "content.xml");
        if (!content) return fail(content.error());
        auto sheets = parse_ods_sheet_list(*content);
        if (sheets.empty()) {
            return gs::core::make_error(ErrorCode::ParseError, "ODS workbook has no sheets");
        }
        return sheets;
    }
    auto wb = parse_workbook(za);
    if (!wb) return fail(wb.error());
    return wb->sheets;
#endif
} GS_IO_CATCH_ALLOC("excel_list_sheets")

Result<std::vector<ExcelArchiveEntry>> excel_archive_entries(const std::filesystem::path& path) {
#if !GS_IO_HAS_LIBZIP
    (void)path;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for Excel inspection");
#else
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return gs::core::make_error(ErrorCode::FileNotFound, "Excel file not found: " + p);
    }
    int err = 0;
    zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return gs::core::make_error(ErrorCode::ParseError, "cannot open Excel archive: " + p, msg);
    }
    std::vector<ExcelArchiveEntry> out;
    const zip_int64_t n = zip_get_num_entries(za, 0);
    for (zip_int64_t i = 0; i < n; ++i) {
        zip_stat_t st;
        zip_stat_init(&st);
        if (zip_stat_index(za, static_cast<zip_uint64_t>(i), 0, &st) != 0) continue;
        ExcelArchiveEntry e;
        e.name = st.name ? st.name : "";
        e.size = static_cast<uint64_t>(st.size);
        e.crc32 = static_cast<uint32_t>(st.crc);
        out.push_back(std::move(e));
    }
    zip_close(za);
    return out;
#endif
}

Result<std::string> excel_read_part(const std::filesystem::path& path, std::string_view member_name) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)member_name;
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for Excel inspection");
#else
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return gs::core::make_error(ErrorCode::FileNotFound, "Excel file not found: " + p);
    }
    int err = 0;
    zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return gs::core::make_error(ErrorCode::ParseError, "cannot open Excel archive: " + p, msg);
    }
    auto r = zip_read_entry(za, std::string(member_name));
    zip_close(za);
    return r;
#endif
}

// --- public: reading ---------------------------------------------------------

Result<TabularTable> excel_read_sheet(const std::filesystem::path& path,
                                      const ExcelImportOptions& opts,
                                      gs::core::JobContext* job) try {
    if (job && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "operation cancelled");
    }
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return gs::core::make_error(ErrorCode::FileNotFound, "Excel file not found: " + p);
    }
    const ExcelFormat fmt = excel_format_from_path(path);
    if (job) job->report_progress(0.05, "open");

    // OpenDocument Spreadsheet (.ods)
    if (fmt == ExcelFormat::Ods) {
        return read_ods_impl(path, opts, job);
    }

    // Legacy .XLS: OLE2 CFBF + BIFF5/BIFF8 via tabular_text.
    if (fmt == ExcelFormat::Xls) {
        auto raw = read_legacy_xls(path);
        if (!raw) return fail(raw.error());
        std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(raw->data()), raw->size());
        uint32_t target_idx = opts.sheet_index;
        if (!opts.sheet.empty()) {
            auto bsheets = biff_list_sheets(bytes);
            if (!bsheets) return fail(bsheets.error());
            bool found = false;
            for (const auto& bs : *bsheets) {
                if (bs.name == opts.sheet) {
                    target_idx = bs.index;
                    found = true;
                    break;
                }
            }
            if (!found) {
                return gs::core::make_error(ErrorCode::InvalidArgument,
                                            "worksheet not found: " + opts.sheet);
            }
        }
        auto parsed = parse_biff_sheet(bytes, target_idx, opts.detect_dates);
        if (!parsed) return fail(parsed.error());
        TabularTable out = std::move(*parsed);
        out.format = TabularFormat::Biff;
        if (opts.first_row_headers && !out.rows.empty()) {
            std::vector<std::string> headers;
            for (const auto& c : out.rows.front()) {
                if (c.is_text()) headers.push_back(c.text);
                else if (c.is_number() || c.is_datetime()) headers.push_back(format_double(c.number));
                else headers.push_back(std::string());
            }
            out.headers = std::move(headers);
            out.rows.erase(out.rows.begin());
        }
        if (opts.max_rows > 0 && out.rows.size() > opts.max_rows) out.rows.resize(opts.max_rows);
        if (job) job->report_progress(1.0, "done");
        return out;
    }

#if !GS_IO_HAS_LIBZIP
    return gs::core::make_error(ErrorCode::UnsupportedFormat,
                                "libzip support was not compiled in for XLSX/XLSM import");
#else
    int err = 0;
    zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return gs::core::make_error(ErrorCode::ParseError, "cannot open Excel archive: " + p, msg);
    }
    struct ZipGuard {
        zip_t* za;
        ~ZipGuard() { if (za) zip_close(za); }
    } guard{za};

    auto wb = parse_workbook(za);
    if (!wb) return fail(wb.error());

    // Resolve the requested sheet.
    const ExcelSheetInfo* chosen = nullptr;
    if (!opts.sheet.empty()) {
        for (const auto& s : wb->sheets) {
            if (s.name == opts.sheet) { chosen = &s; break; }
        }
        if (!chosen) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "worksheet not found: " + opts.sheet);
        }
    } else {
        for (const auto& s : wb->sheets) {
            if (s.index == opts.sheet_index) { chosen = &s; break; }
        }
        if (!chosen) {
            return gs::core::make_error(ErrorCode::InvalidArgument,
                                        "worksheet index out of range: " + std::to_string(opts.sheet_index));
        }
    }
    if (job) job->report_progress(0.2, "workbook");

    // Shared strings (optional).
    std::vector<std::string> shared;
    if (auto sst = zip_read_entry(za, "xl/sharedStrings.xml")) {
        shared = parse_shared_strings(*sst);
    }
    if (job) job->report_progress(0.4, "shared strings");

    // Styles (optional).
    StyleInfo styles;
    if (auto st = zip_read_entry(za, "xl/styles.xml")) {
        styles = parse_styles(*st);
    }
    if (job) job->report_progress(0.5, "styles");

    auto sheet_xml = zip_read_entry(za, chosen->part_path);
    if (!sheet_xml) return fail(sheet_xml.error());
    if (job && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "operation cancelled");
    }

    auto parsed = parse_sheet_xml(*sheet_xml, shared, styles, opts.detect_dates, wb->date1904);
    if (!parsed) return fail(parsed.error());
    if (job) job->report_progress(0.85, "cells");

    TabularTable out;
    out.format = TabularFormat::Csv;  // generic tabular carrier
    if (opts.first_row_headers && !parsed->rows.empty()) {
        const auto& hdr = parsed->rows.front();
        out.headers.reserve(hdr.size());
        for (const auto& c : hdr) {
            if (c.is_text()) out.headers.push_back(c.text);
            else if (c.is_number() || c.is_datetime()) out.headers.push_back(format_double(c.number));
            else out.headers.push_back(std::string());
        }
        out.rows.assign(parsed->rows.begin() + 1, parsed->rows.end());
    } else {
        out.rows = std::move(parsed->rows);
    }
    if (opts.max_rows > 0 && out.rows.size() > opts.max_rows) out.rows.resize(opts.max_rows);
    if (job) job->report_progress(1.0, "done");
    return out;
#endif
} GS_IO_CATCH_ALLOC("excel_read_sheet")

Result<TabularTable> excel_read_file(const std::filesystem::path& path,
                                     const ExcelImportOptions& opts,
                                     gs::core::JobContext* job) {
    return excel_read_sheet(path, opts, job);
}

// --- public: non-destructive editing -----------------------------------------

Result<void> excel_apply_edits(const std::filesystem::path& path,
                               const std::vector<ExcelSheetEdit>& edits,
                               gs::core::JobContext* job) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)edits; (void)job;
    return fail(ErrorCode::UnsupportedFormat,
                "libzip support was not compiled in for Excel editing");
#else
    if (job && job->is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled, "operation cancelled");
    }
    const std::string p = to_utf8(path);
    if (!std::filesystem::exists(path)) {
        return fail(ErrorCode::FileNotFound, "Excel file not found: " + p);
    }
    const ExcelFormat fmt = excel_format_from_path(path);
    if (fmt == ExcelFormat::Xls || fmt == ExcelFormat::Ods) {
        return fail(ErrorCode::UnsupportedFormat,
            "non-destructive editing is only supported for .XLSX/.XLSM workbooks");
    }
    if (edits.empty()) return gs::core::ok_result();

    // Merge edits per sheet (later edits to the same cell win).
    struct SheetPlan {
        std::string sheet;
        std::map<std::pair<uint32_t, uint32_t>, TabularCell> cells;
    };
    std::vector<SheetPlan> plans;
    for (const auto& e : edits) {
        if (e.sheet.empty()) {
            return fail(ErrorCode::InvalidArgument,
                "excel_apply_edits: ExcelSheetEdit.sheet must not be empty");
        }
        auto it = std::find_if(plans.begin(), plans.end(),
                               [&](const SheetPlan& sp) { return sp.sheet == e.sheet; });
        if (it == plans.end()) {
            plans.push_back(SheetPlan{e.sheet, {}});
            it = std::prev(plans.end());
        }
        for (const auto& c : e.cells) {
            if (c.row >= 1'048'576u || c.col >= 16'384u) {
                return fail(ErrorCode::InvalidArgument,
                    "excel_apply_edits: cell out of Excel sheet bounds");
            }
            it->cells[{c.row, c.col}] = c.cell;
        }
    }

    // First pass (read-only) — resolve parts and build the new sheet XMLs.
    std::vector<std::pair<std::string, std::string>> new_parts;  // (part_path, xml)
    {
        int err = 0;
        zip_t* za = zip_open(p.c_str(), ZIP_RDONLY, &err);
        if (!za) {
            zip_error_t ze;
            zip_error_init_with_code(&ze, err);
            const std::string msg = zip_error_strerror(&ze);
            zip_error_fini(&ze);
            return fail(ErrorCode::ParseError,
                "cannot open Excel archive: " + p, msg);
        }
        struct ZipGuard {
            zip_t* za;
            ~ZipGuard() { if (za) zip_close(za); }
        } guard{za};

        auto wb = parse_workbook(za);
        if (!wb) return fail(wb.error());

        StyleInfo styles;
        if (auto st = zip_read_entry(za, "xl/styles.xml")) styles = parse_styles(*st);
        const uint32_t date_style = styles.date_style_known ? styles.date_style_index : 0;

        for (const auto& plan : plans) {
            const ExcelSheetInfo* info = nullptr;
            for (const auto& s : wb->sheets) {
                if (s.name == plan.sheet) { info = &s; break; }
            }
            if (!info) {
                return fail(ErrorCode::InvalidArgument,
                    "excel_apply_edits: worksheet not found: " + plan.sheet);
            }
            auto sheet_xml = zip_read_entry(za, info->part_path);
            if (!sheet_xml) return fail(sheet_xml.error());

            SheetEditor ed;
            if (!parse_sheet_for_edit(*sheet_xml, ed)) {
                return fail(ErrorCode::ParseError,
                    "excel_apply_edits: worksheet XML is malformed: " + info->part_path);
            }
            for (const auto& [rc, cell] : plan.cells) {
                ExcelCellEdit ce;
                ce.row = rc.first;
                ce.col = rc.second;
                ce.cell = cell;
                apply_cell_edit(ed, ce, date_style);
            }
            new_parts.emplace_back(info->part_path, serialize_sheet(ed));
            if (job) job->report_progress(0.3, "prepare");
        }
    }

    // Second pass — open writable and replace ONLY the touched parts.
    {
        int err = 0;
        zip_t* za = zip_open(p.c_str(), ZIP_CREATE, &err);
        if (!za) {
            zip_error_t ze;
            zip_error_init_with_code(&ze, err);
            const std::string msg = zip_error_strerror(&ze);
            zip_error_fini(&ze);
            return fail(ErrorCode::ParseError,
                "cannot open Excel archive for update: " + p, msg);
        }
        for (const auto& [part, xml] : new_parts) {
            auto r = zip_put_entry(za, part, xml);
            if (!r) {
                zip_discard(za);
                return fail(r.error());
            }
        }
        if (zip_close(za) != 0) {
            const std::string msg = zip_error_message(za);
            zip_discard(za);
            return fail(ErrorCode::ParseError,
                "failed to finalize Excel archive: " + p, msg);
        }
    }
    if (job) job->report_progress(1.0, "done");
    return gs::core::ok_result();
#endif
}

Result<void> excel_set_cells(const std::filesystem::path& path,
                             std::string_view sheet,
                             const std::vector<ExcelCellEdit>& cells,
                             gs::core::JobContext* job) {
    ExcelSheetEdit e;
    e.sheet = std::string(sheet);
    e.cells = cells;
    return excel_apply_edits(path, {std::move(e)}, job);
}

// --- public: writing ---------------------------------------------------------

namespace {

[[nodiscard]] Result<void> validate_sheet_names(std::span<const ExcelNamedTable> sheets) {
    if (sheets.empty()) {
        return fail(ErrorCode::InvalidArgument,
            "excel_write_workbook: at least one sheet is required");
    }
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        const std::string& n = sheets[i].name;
        if (n.empty() || n.size() > 31) {
            return fail(ErrorCode::InvalidArgument,
                "sheet name must be 1..31 characters: '" + n + "'");
        }
        for (char c : n) {
            if (c == '[' || c == ']' || c == ':' || c == '*' || c == '?' || c == '/' ||
                c == '\\' || static_cast<unsigned char>(c) < 0x20) {
                return fail(ErrorCode::InvalidArgument,
                    "sheet name contains an invalid character: '" + n + "'");
            }
        }
        if (n.front() == '\'' || n.back() == '\'') {
            return fail(ErrorCode::InvalidArgument,
                "sheet name must not start or end with an apostrophe: '" + n + "'");
        }
        for (std::size_t j = i + 1; j < sheets.size(); ++j) {
            if (iequals(sheets[i].name, sheets[j].name)) {
                return fail(ErrorCode::InvalidArgument,
                    "duplicate sheet name (Excel names are case-insensitive): '" + n + "'");
            }
        }
    }
    return gs::core::ok_result();
}

[[nodiscard]] Result<void> write_workbook_impl(const std::filesystem::path& path,
                                               std::span<const ExcelNamedTable> sheets,
                                               ExcelFormat format,
                                               bool first_row_headers,
                                               gs::core::JobContext* job) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)sheets; (void)format; (void)first_row_headers; (void)job;
    return fail(ErrorCode::UnsupportedFormat,
                "libzip support was not compiled in for Excel writing");
#else
    if (format == ExcelFormat::Xls) {
        return fail(ErrorCode::UnsupportedFormat,
            "writing legacy .XLS (BIFF) workbooks is not supported; use .XLSX/.XLSM/.ODS");
    }
    if (format == ExcelFormat::Ods) {
        return write_ods_workbook(path, sheets, first_row_headers, job);
    }
    auto valid = validate_sheet_names(sheets);
    if (!valid) return valid;
    if (job && job->is_cancelled()) {
        return fail(ErrorCode::Cancelled, "operation cancelled");
    }

    // [Content_Types].xml
    std::string content_types = std::string(kXmlDecl) +
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"";
    content_types += (format == ExcelFormat::Xlsm)
        ? "application/vnd.ms-excel.sheet.macroEnabled.main+xml"
        : "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml";
    content_types += "\"/>";
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        content_types += "<Override PartName=\"/xl/worksheets/sheet" + std::to_string(i + 1) +
            ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>";
    }
    content_types +=
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "</Types>";

    // _rels/.rels
    const std::string root_rels = std::string(kXmlDecl) +
        "<Relationships xmlns=\"" + kPkgRelNs + "\">"
        "<Relationship Id=\"rId1\" Type=\"" + kRelNs + "/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "</Relationships>";

    // xl/workbook.xml
    std::string workbook = std::string(kXmlDecl) +
        "<workbook xmlns=\"" + kMainNs + "\" xmlns:r=\"" + kRelNs + "\">"
        "<sheets>";
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        workbook += "<sheet name=\"" + xml_escape(sheets[i].name) + "\" sheetId=\"" +
                    std::to_string(i + 1) + "\" r:id=\"rId" + std::to_string(i + 1) + "\"/>";
    }
    workbook += "</sheets></workbook>";

    // xl/_rels/workbook.xml.rels
    std::string wb_rels = std::string(kXmlDecl) +
        "<Relationships xmlns=\"" + kPkgRelNs + "\">";
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        wb_rels += "<Relationship Id=\"rId" + std::to_string(i + 1) + "\" Type=\"" + kRelNs +
                   "/worksheet\" Target=\"worksheets/sheet" + std::to_string(i + 1) + ".xml\"/>";
    }
    wb_rels += "<Relationship Id=\"rId" + std::to_string(sheets.size() + 1) + "\" Type=\"" + kRelNs +
               "/styles\" Target=\"styles.xml\"/>";
    wb_rels += "</Relationships>";

    // Write the archive to a temp file then atomically replace the destination.
    std::filesystem::path tmp = path;
    tmp += ".tmp-t030";
    const std::string tmp_u8 = to_utf8(tmp);
    int err = 0;
    zip_t* za = zip_open(tmp_u8.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!za) {
        std::error_code ec;
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return fail(ErrorCode::ParseError,
            "cannot create Excel archive: " + tmp_u8, msg);
    }
    auto put = [&](const std::string& name, const std::string& data) -> Result<void> {
        return zip_put_entry(za, name, data);
    };
    Result<void> failure = gs::core::ok_result();
    do {
        if (auto r = put("[Content_Types].xml", content_types); !r) { failure = r; break; }
        if (auto r = put("_rels/.rels", root_rels); !r) { failure = r; break; }
        if (auto r = put("xl/workbook.xml", workbook); !r) { failure = r; break; }
        if (auto r = put("xl/_rels/workbook.xml.rels", wb_rels); !r) { failure = r; break; }
        if (auto r = put("xl/styles.xml", build_styles_xml()); !r) { failure = r; break; }
        for (std::size_t i = 0; i < sheets.size(); ++i) {
            if (job && job->is_cancelled()) {
                failure = fail(ErrorCode::Cancelled, "operation cancelled");
                break;
            }
            const std::string sheet_xml = build_sheet_xml(sheets[i].table, first_row_headers);
            if (auto r = put("xl/worksheets/sheet" + std::to_string(i + 1) + ".xml", sheet_xml); !r) {
                failure = r;
                break;
            }
            if (job) job->report_progress(0.5 + 0.5 * double(i + 1) / double(sheets.size()), "sheets");
        }
    } while (false);

    if (failure) {
        // Success: finalize the archive and move it into place.
        if (zip_close(za) != 0) {
            const std::string msg = zip_error_message(za);
            zip_discard(za);
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return fail(ErrorCode::ParseError,
                "failed to finalize Excel archive: " + tmp_u8, msg);
        }
        za = nullptr;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            // Windows rename does not overwrite; remove destination then retry.
            std::filesystem::remove(path, ec);
            ec.clear();
            std::filesystem::rename(tmp, path, ec);
            if (ec) {
                std::error_code rmec;
                std::filesystem::remove(tmp, rmec);
                return fail(ErrorCode::ParseError,
                    "cannot replace Excel file: " + to_utf8(path), ec.message());
            }
        }
        if (job) job->report_progress(1.0, "done");
        return gs::core::ok_result();
    }

    zip_discard(za);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return failure;
#endif
}

}  // namespace

Result<void> excel_write_new(const std::filesystem::path& path,
                             const TabularTable& table,
                             const ExcelWriteOptions& opts,
                             gs::core::JobContext* job) {
    if (opts.sheet_name.empty() || opts.sheet_name.size() > 31) {
        return fail(ErrorCode::InvalidArgument,
            "sheet name must be 1..31 characters");
    }
    ExcelNamedTable nt;
    nt.name = opts.sheet_name;
    nt.table = table;
    const ExcelFormat eff_fmt = (opts.format == ExcelFormat::Ods ||
                                 excel_format_from_path(path) == ExcelFormat::Ods)
                                    ? ExcelFormat::Ods
                                    : opts.format;
    return write_workbook_impl(path, std::span<const ExcelNamedTable>(&nt, 1), eff_fmt,
                               opts.first_row_headers, job);
}

Result<void> excel_write_workbook(const std::filesystem::path& path,
                                  std::span<const ExcelNamedTable> sheets,
                                  ExcelFormat format,
                                  bool first_row_headers,
                                  gs::core::JobContext* job) {
    return write_workbook_impl(path, sheets, format, first_row_headers, job);
}

Result<TabularTable> read_ods_sheet(const std::filesystem::path& path,
                                    const ExcelImportOptions& opts,
                                    gs::core::JobContext* job) try {
    return read_ods_impl(path, opts, job);
} GS_IO_CATCH_ALLOC("read_ods_sheet")

Result<void> write_ods_sheet(const std::filesystem::path& path,
                             const TabularTable& table,
                             const ExcelWriteOptions& opts,
                             gs::core::JobContext* job) {
    if (opts.sheet_name.empty() || opts.sheet_name.size() > 31) {
        return fail(ErrorCode::InvalidArgument,
            "sheet name must be 1..31 characters");
    }
    ExcelNamedTable nt;
    nt.name = opts.sheet_name;
    nt.table = table;
    return write_ods_workbook(path, std::span<const ExcelNamedTable>(&nt, 1),
                              opts.first_row_headers, job);
}

Result<void> write_ods_workbook(const std::filesystem::path& path,
                                std::span<const ExcelNamedTable> sheets,
                                bool first_row_headers,
                                gs::core::JobContext* job) {
#if !GS_IO_HAS_LIBZIP
    (void)path; (void)sheets; (void)first_row_headers; (void)job;
    return fail(ErrorCode::UnsupportedFormat,
                "libzip support was not compiled in for ODS writing");
#else
    auto valid = validate_sheet_names(sheets);
    if (!valid) return valid;
    if (job && job->is_cancelled()) {
        return fail(ErrorCode::Cancelled, "operation cancelled");
    }

    const std::string mimetype = "application/vnd.oasis.opendocument.spreadsheet";
    const std::string manifest =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" "
        "manifest:version=\"1.2\">"
        "<manifest:file-entry manifest:full-path=\"/\" "
        "manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>"
        "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
        "</manifest:manifest>";
    const std::string content_xml = build_ods_content_xml(sheets, first_row_headers);

    std::filesystem::path tmp = path;
    tmp += ".tmp-ods";
    const std::string tmp_u8 = to_utf8(tmp);
    int err = 0;
    zip_t* za = zip_open(tmp_u8.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!za) {
        zip_error_t ze;
        zip_error_init_with_code(&ze, err);
        const std::string msg = zip_error_strerror(&ze);
        zip_error_fini(&ze);
        return fail(ErrorCode::ParseError, "cannot create ODS archive: " + tmp_u8, msg);
    }

    Result<void> failure = gs::core::ok_result();
    do {
        // ODF spec requires `mimetype` as the first entry stored uncompressed.
        if (auto r = zip_put_entry(za, "mimetype", mimetype); !r) { failure = r; break; }
        const zip_int64_t midx = zip_name_locate(za, "mimetype", 0);
        if (midx >= 0) {
            (void)zip_set_file_compression(za, static_cast<zip_uint64_t>(midx), ZIP_CM_STORE, 0);
        }
        if (auto r = zip_put_entry(za, "META-INF/manifest.xml", manifest); !r) { failure = r; break; }
        if (auto r = zip_put_entry(za, "content.xml", content_xml); !r) { failure = r; break; }
    } while (false);

    if (failure) {
        if (zip_close(za) != 0) {
            const std::string msg = zip_error_message(za);
            zip_discard(za);
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return fail(ErrorCode::ParseError, "failed to finalize ODS archive: " + tmp_u8, msg);
        }
        std::error_code ec;
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(path, ec);
            ec.clear();
            std::filesystem::rename(tmp, path, ec);
            if (ec) {
                std::error_code rmec;
                std::filesystem::remove(tmp, rmec);
                return fail(ErrorCode::ParseError,
                            "cannot replace ODS file: " + to_utf8(path), ec.message());
            }
        }
        if (job) job->report_progress(1.0, "done");
        return gs::core::ok_result();
    }

    zip_discard(za);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return failure;
#endif
}

}  // namespace gs::io
