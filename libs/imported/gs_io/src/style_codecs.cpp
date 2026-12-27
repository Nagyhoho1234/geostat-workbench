// =============================================================================
//  gs_io/style_codecs.cpp — .CLR, .LVL, .CLS, .SSUV/.COLORCLASS/.SYMBOLCLASS,
//  .SET, .LBT parsers & serializers (Task T-031).
// =============================================================================

#include "style_codecs.hpp"

#ifndef GS_IO_HAS_JSON
#define GS_IO_HAS_JSON 0
#endif

#if GS_IO_HAS_JSON
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::io {
namespace {

#if GS_IO_HAS_JSON
using json = nlohmann::json;
#endif

std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::string to_lower_copy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Tokenizes space-delimited line respecting double-quoted fields.
std::vector<std::string> split_quoted(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= line.size()) break;
        if (line[i] == '"') {
            ++i;
            std::string tok;
            while (i < line.size()) {
                if (line[i] == '"') {
                    if (i + 1 < line.size() && line[i + 1] == '"') {
                        tok.push_back('"');
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    tok.push_back(line[i++]);
                }
            }
            out.push_back(std::move(tok));
        } else {
            size_t start = i;
            while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            out.emplace_back(line.substr(start, i - start));
        }
    }
    return out;
}

bool parse_double(std::string_view s, double& out) noexcept {
    s = trim_sv(s);
    if (s.empty()) return false;
    if (s.size() > 1 && s.front() == '+' &&
        ((s[1] >= '0' && s[1] <= '9') || s[1] == '.')) {
        s.remove_prefix(1);
    }
    auto r = gs::core::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

bool parse_int(std::string_view s, int& out) noexcept {
    s = trim_sv(s);
    if (s.empty()) return false;
    auto r = gs::core::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

#if GS_IO_HAS_JSON
json rgba_to_json(core::ColorRGBA c) {
    return json::array({c.r, c.g, c.b, c.a});
}

core::ColorRGBA rgba_from_json(const json& j) {
    if (j.is_array() && j.size() >= 3) {
        return core::ColorRGBA{
            static_cast<uint8_t>(std::clamp(j[0].get<int>(), 0, 255)),
            static_cast<uint8_t>(std::clamp(j[1].get<int>(), 0, 255)),
            static_cast<uint8_t>(std::clamp(j[2].get<int>(), 0, 255)),
            static_cast<uint8_t>(j.size() >= 4 ? std::clamp(j[3].get<int>(), 0, 255) : 255)};
    }
    if (j.is_string()) {
        auto r = parse_color_string(j.get<std::string>());
        if (r) return *r;
    }
    return core::ColorRGBA{0, 0, 0, 255};
}
#endif

int clr_interp_to_code(core::InterpolationMode m) noexcept {
    switch (m) {
        case core::InterpolationMode::Linear:      return 1;
        case core::InterpolationMode::Reverse:     return 2;
        case core::InterpolationMode::Cosine:      return 3;
        case core::InterpolationMode::FlatStart:   return 4;
        case core::InterpolationMode::FlatMiddle:  return 5;
        case core::InterpolationMode::FlatEnd:     return 6;
        case core::InterpolationMode::HslCw:       return 7;
        case core::InterpolationMode::HslCcw:      return 8;
        case core::InterpolationMode::HslShortest: return 9;
        case core::InterpolationMode::HslLongest:  return 10;
    }
    return 1;
}

std::optional<core::InterpolationMode> clr_interp_from_token(std::string_view tok) {
    if (auto named = core::parse_interpolation_mode(tok)) return named;
    int code = 0;
    if (!parse_int(tok, code)) return std::nullopt;
    switch (code) {
        case 0:
        case 1:  return core::InterpolationMode::Linear;
        case 2:  return core::InterpolationMode::Reverse;
        case 3:  return core::InterpolationMode::Cosine;
        case 4:  return core::InterpolationMode::FlatStart;
        case 5:  return core::InterpolationMode::FlatMiddle;
        case 6:  return core::InterpolationMode::FlatEnd;
        case 7:  return core::InterpolationMode::HslCw;
        case 8:  return core::InterpolationMode::HslCcw;
        case 9:  return core::InterpolationMode::HslShortest;
        case 10: return core::InterpolationMode::HslLongest;
        default: return std::nullopt;
    }
}

std::optional<std::string> normalize_clr_stretch(std::string_view s) {
    const std::string low = to_lower_copy(trim_sv(s));
    if (low.empty() || low == "none") return std::string("None");
    if (low == "even") return std::string("Even");
    if (low == "equalize" || low == "equalized") return std::string("Equalize");
    return std::nullopt;
}

} // namespace

core::Result<core::ColorRGBA> parse_color_string(std::string_view text) {
    text = trim_sv(text);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = trim_sv(text.substr(1, text.size() - 2));
    }
    if (text.empty()) {
        return core::make_error(core::ErrorCode::ParseError, "Empty color string");
    }
    const std::string low = to_lower_copy(text);
    static const std::unordered_map<std::string, core::ColorRGBA> kNamed = {
        {"black", {0, 0, 0, 255}}, {"white", {255, 255, 255, 255}},
        {"red", {255, 0, 0, 255}}, {"green", {0, 128, 0, 255}},
        {"lime", {0, 255, 0, 255}}, {"blue", {0, 0, 255, 255}},
        {"cyan", {0, 255, 255, 255}}, {"magenta", {255, 0, 255, 255}},
        {"yellow", {255, 255, 0, 255}}, {"gray", {128, 128, 128, 255}},
        {"grey", {128, 128, 128, 255}}, {"orange", {255, 165, 0, 255}},
        {"purple", {128, 0, 128, 255}}, {"brown", {165, 42, 42, 255}},
        {"baby blue", {137, 207, 240, 255}}, {"none", {0, 0, 0, 0}},
    };
    if (auto it = kNamed.find(low); it != kNamed.end()) return it->second;

    // "Rxxx Gyyy Bzzz [Aaaa]"
    auto toks = split_quoted(text);
    if (toks.size() == 3 || toks.size() == 4) {
        int r = 0, g = 0, b = 0, a = 255;
        auto parse_ch = [](std::string_view t, char expected, int& out) -> bool {
            if (t.size() < 2) return false;
            if (std::toupper(static_cast<unsigned char>(t[0])) != expected) return false;
            return parse_int(t.substr(1), out) && out >= 0 && out <= 255;
        };
        if (parse_ch(toks[0], 'R', r) && parse_ch(toks[1], 'G', g) && parse_ch(toks[2], 'B', b) &&
            (toks.size() == 3 || parse_ch(toks[3], 'A', a))) {
            return core::ColorRGBA{static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                                   static_cast<uint8_t>(b), static_cast<uint8_t>(a)};
        }
    }
    return core::make_error(core::ErrorCode::ParseError, "Unrecognized color syntax", std::string(text));
}

std::string format_color_rgba(core::ColorRGBA c) {
    return "R" + std::to_string(c.r) + " G" + std::to_string(c.g) +
           " B" + std::to_string(c.b) + " A" + std::to_string(c.a);
}

// --- .CLR --------------------------------------------------------------------
core::Result<core::Colormap> parse_clr(std::string_view text, std::string* stretch_out) {
    text = trim_sv(text);
    if (text.empty()) return core::make_error(core::ErrorCode::ParseError, "Empty CLR input");
    if (stretch_out) *stretch_out = "None";

    if (text.front() == '{') {
#if !GS_IO_HAS_JSON
        return core::make_error(core::ErrorCode::UnsupportedFormat,
                                "nlohmann::json support was not compiled in");
#else
        try {
            const json j = json::parse(text);
            core::Colormap cm;
            cm.name = j.value("name", std::string("Custom"));
            cm.logarithmic = j.value("logarithmic", false);
            cm.reversed = j.value("reversed", false);
            cm.use_data_limits = j.value("use_data_limits", true);
            cm.data_min = j.value("data_min", 0.0);
            cm.data_max = j.value("data_max", 1.0);
            if (j.contains("interpolation_mode")) {
                if (auto m = core::parse_interpolation_mode(j["interpolation_mode"].get<std::string>())) {
                    cm.interp = *m;
                }
            }
            if (j.contains("stretch") && j["stretch"].is_string()) {
                auto norm = normalize_clr_stretch(j["stretch"].get<std::string>());
                if (!norm) {
                    return core::make_error(core::ErrorCode::ParseError,
                                            "Unknown CLR stretch mode",
                                            j["stretch"].get<std::string>());
                }
                if (stretch_out) *stretch_out = *norm;
            }
            for (const auto& s : j.value("color_stops", json::array())) {
                cm.color_stops.push_back(core::ColorStop{s.at("pos").get<double>(), rgba_from_json(s.at("rgba"))});
            }
            for (const auto& o : j.value("opacity_stops", json::array())) {
                cm.opacity_stops.push_back(core::OpacityStop{o.at("pos").get<double>(), o.at("opacity").get<float>()});
            }
            return cm;
        } catch (const std::exception& e) {
            return core::make_error(core::ErrorCode::ParseError, "Invalid JSON CLR", e.what());
        }
#endif
    }

    // Legacy Surfer ASCII: "ColorMap <ver> <interp>" followed by "pos_percent R G B [A]"
    std::istringstream iss{std::string(text)};
    std::string line;
    if (!std::getline(iss, line)) return core::make_error(core::ErrorCode::ParseError, "Missing CLR header");
    auto hdr = split_quoted(line);
    if (hdr.empty() || to_lower_copy(hdr[0]) != "colormap") {
        return core::make_error(core::ErrorCode::ParseError, "Expected 'ColorMap' header in CLR");
    }
    core::Colormap cm;
    cm.name = "Imported CLR";
    if (hdr.size() >= 3) {
        if (auto m = clr_interp_from_token(hdr[2])) {
            cm.interp = *m;
        }
    }
    while (std::getline(iss, line)) {
        auto toks = split_quoted(line);
        if (toks.size() < 4) continue;
        double pct = 0.0;
        int r = 0, g = 0, b = 0, a = 255;
        if (!parse_double(toks[0], pct) || !parse_int(toks[1], r) ||
            !parse_int(toks[2], g) || !parse_int(toks[3], b)) {
            return core::make_error(core::ErrorCode::ParseError, "Malformed CLR stop row", line);
        }
        if (toks.size() >= 5 && !parse_int(toks[4], a)) {
            return core::make_error(core::ErrorCode::ParseError, "Malformed CLR alpha", line);
        }
        cm.color_stops.push_back(core::ColorStop{
            std::clamp(pct / 100.0, 0.0, 1.0),
            core::ColorRGBA{static_cast<uint8_t>(std::clamp(r, 0, 255)),
                            static_cast<uint8_t>(std::clamp(g, 0, 255)),
                            static_cast<uint8_t>(std::clamp(b, 0, 255)),
                            static_cast<uint8_t>(std::clamp(a, 0, 255))}});
    }
    if (cm.color_stops.empty()) {
        return core::make_error(core::ErrorCode::ParseError, "CLR contains no color stops");
    }
    return cm;
}

std::string serialize_clr_ascii(const core::Colormap& cmap) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "ColorMap 2 " << clr_interp_to_code(cmap.interp) << "\n";
    for (const auto& s : cmap.color_stops) {
        oss << (s.position_0_1 * 100.0) << ' ' << int(s.color.r) << ' '
            << int(s.color.g) << ' ' << int(s.color.b) << ' ' << int(s.color.a) << '\n';
    }
    return oss.str();
}

std::string serialize_clr_json(const core::Colormap& cmap, std::string_view stretch) {
#if !GS_IO_HAS_JSON
    (void)cmap; (void)stretch;
    return {};
#else
    json j;
    j["format"] = "clr";
    j["version"] = 2;
    j["name"] = cmap.name;
    j["interpolation_mode"] = std::string(core::interpolation_mode_name(cmap.interp));
    j["logarithmic"] = cmap.logarithmic;
    j["reversed"] = cmap.reversed;
    j["use_data_limits"] = cmap.use_data_limits;
    j["data_min"] = cmap.data_min;
    j["data_max"] = cmap.data_max;
    j["stretch"] = normalize_clr_stretch(stretch).value_or(std::string("None"));
    j["color_stops"] = json::array();
    for (const auto& s : cmap.color_stops) {
        j["color_stops"].push_back({{"pos", s.position_0_1}, {"rgba", rgba_to_json(s.color)}});
    }
    j["opacity_stops"] = json::array();
    for (const auto& o : cmap.opacity_stops) {
        j["opacity_stops"].push_back({{"pos", o.position_0_1}, {"opacity", o.opacity_0_1}});
    }
    return j.dump(2);
#endif
}

// --- .LVL --------------------------------------------------------------------
core::Result<core::LevelTable> parse_lvl(std::string_view text) {
    text = trim_sv(text);
    if (text.empty()) return core::make_error(core::ErrorCode::ParseError, "Empty LVL input");

    if (text.front() == '{') {
#if !GS_IO_HAS_JSON
        return core::make_error(core::ErrorCode::UnsupportedFormat,
                                "nlohmann::json support was not compiled in");
#else
        try {
            const json j = json::parse(text);
            core::LevelTable tbl;
            for (const auto& lv : j.at("levels")) {
                core::ContourLevel cl;
                cl.z = lv.at("z").get<double>();
                cl.show_label = lv.value("show_label", false);
                cl.show_hachure = lv.value("show_hachure", false);
                if (lv.contains("line")) {
                    const auto& l = lv["line"];
                    cl.line.pattern_name = l.value("style", std::string("Solid"));
                    cl.line.width_in = l.value("width_in", 0.0f);
                    if (l.contains("color")) cl.line.color = rgba_from_json(l["color"]);
                }
                if (lv.contains("fill")) {
                    const auto& f = lv["fill"];
                    cl.fill.pattern_name = f.value("pattern", std::string("None"));
                    cl.fill.bg_opaque = f.value("bg_opaque", false);
                    if (f.contains("fg_color")) cl.fill.fg_color = rgba_from_json(f["fg_color"]);
                    if (f.contains("bg_color")) cl.fill.bg_color = rgba_from_json(f["bg_color"]);
                }
                tbl.levels.push_back(std::move(cl));
            }
            core::sort_levels(tbl);
            return tbl;
        } catch (const std::exception& e) {
            return core::make_error(core::ErrorCode::ParseError, "Invalid JSON LVL", e.what());
        }
#endif
    }

    // Legacy LVL3 / LVL2 ASCII
    std::istringstream iss{std::string(text)};
    std::string line;
    if (!std::getline(iss, line)) return core::make_error(core::ErrorCode::ParseError, "Missing LVL header");
    const std::string hdr = to_lower_copy(trim_sv(line));
    if (hdr.rfind("lvl", 0) != 0) {
        return core::make_error(core::ErrorCode::ParseError, "Expected LVL2/LVL3 header", line);
    }
    core::LevelTable tbl;
    while (std::getline(iss, line)) {
        auto sv = trim_sv(line);
        if (sv.empty() || sv.front() == '\'' || sv.front() == '#') continue;
        auto toks = split_quoted(sv);
        if (toks.size() < 5) continue;
        core::ContourLevel cl;
        int flags = 0;
        double lw = 0.0;
        if (!parse_double(toks[0], cl.z) || !parse_int(toks[1], flags) || !parse_double(toks[4], lw)) {
            return core::make_error(core::ErrorCode::ParseError, "Malformed LVL row", line);
        }
        cl.show_label = (flags & 1) != 0;
        cl.show_hachure = (flags & 2) != 0;
        if (auto lc = parse_color_string(toks[2])) cl.line.color = *lc;
        cl.line.pattern_name = toks[3];
        cl.line.width_in = static_cast<float>(lw);
        if (toks.size() >= 9) {
            if (auto fg = parse_color_string(toks[5])) cl.fill.fg_color = *fg;
            if (auto bg = parse_color_string(toks[6])) cl.fill.bg_color = *bg;
            cl.fill.pattern_name = toks[7];
            int mode = 0;
            if (parse_int(toks[8], mode)) cl.fill.bg_opaque = (mode != 0);
        }
        tbl.levels.push_back(std::move(cl));
    }
    core::sort_levels(tbl);
    return tbl;
}

std::string serialize_lvl_ascii(const core::LevelTable& table) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "LVL3\n'Level Flags LColor LStyle LWidth FFGColor FBGColor FPattern FMode\n";
    for (const auto& lv : table.levels) {
        const int flags = (lv.show_label ? 1 : 0) | (lv.show_hachure ? 2 : 0);
        oss << lv.z << ' ' << flags
            << " \"" << format_color_rgba(lv.line.color) << "\" \"" << lv.line.pattern_name << "\" "
            << lv.line.width_in
            << " \"" << format_color_rgba(lv.fill.fg_color) << "\" \"" << format_color_rgba(lv.fill.bg_color)
            << "\" \"" << lv.fill.pattern_name << "\" " << (lv.fill.bg_opaque ? 1 : 0) << '\n';
    }
    return oss.str();
}

std::string serialize_lvl_json(const core::LevelTable& table) {
#if !GS_IO_HAS_JSON
    (void)table;
    return {};
#else
    json j;
    j["format"] = "lvl";
    j["version"] = 3;
    j["levels"] = json::array();
    for (const auto& lv : table.levels) {
        j["levels"].push_back({
            {"z", lv.z},
            {"show_label", lv.show_label},
            {"show_hachure", lv.show_hachure},
            {"line", {{"style", lv.line.pattern_name}, {"width_in", lv.line.width_in}, {"color", rgba_to_json(lv.line.color)}}},
            {"fill", {{"pattern", lv.fill.pattern_name}, {"bg_opaque", lv.fill.bg_opaque},
                      {"fg_color", rgba_to_json(lv.fill.fg_color)}, {"bg_color", rgba_to_json(lv.fill.bg_color)}}}
        });
    }
    return j.dump(2);
#endif
}

// --- .CLS --------------------------------------------------------------------
core::Result<ClassedPostFile> parse_cls(std::string_view text) {
    text = trim_sv(text);
    if (text.empty()) return core::make_error(core::ErrorCode::ParseError, "Empty CLS input");
    if (text.front() == '{') {
#if !GS_IO_HAS_JSON
        return core::make_error(core::ErrorCode::UnsupportedFormat,
                                "nlohmann::json support was not compiled in");
#else
        try {
            const json j = json::parse(text);
            ClassedPostFile out;
            out.binning_method = j.value("binning_method", std::string("EqualInterval"));
            for (const auto& c : j.at("classes")) {
                ClassBin b;
                b.name = c.value("name", std::string());
                b.min_inclusive = c.at("min_inclusive").get<double>();
                b.max_exclusive = c.at("max_exclusive").get<double>();
                b.symbol.font_family = c.value("symbol_set", std::string("MSI Default Symbols"));
                b.symbol.glyph_index = c.value("symbol_index", 0u);
                b.symbol.size_in = c.value("size_in", 0.12f);
                if (c.contains("fill_rgba")) b.symbol.fill_color = rgba_from_json(c["fill_rgba"]);
                if (c.contains("line_rgba")) b.symbol.line_color = rgba_from_json(c["line_rgba"]);
                out.classes.push_back(std::move(b));
            }
            return out;
        } catch (const std::exception& e) {
            return core::make_error(core::ErrorCode::ParseError, "Invalid JSON CLS", e.what());
        }
#endif
    }
    // Legacy ASCII CLS: min max "SymbolSet" index size "FillColor" "LineColor" ["Name"]
    std::istringstream iss{std::string(text)};
    std::string line;
    ClassedPostFile out;
    while (std::getline(iss, line)) {
        auto sv = trim_sv(line);
        if (sv.empty() || sv.front() == '\'' || to_lower_copy(sv).rfind("cls", 0) == 0) continue;
        auto toks = split_quoted(sv);
        if (toks.size() < 6) continue;
        ClassBin b;
        int idx = 0;
        double sz = 0.12;
        if (!parse_double(toks[0], b.min_inclusive) || !parse_double(toks[1], b.max_exclusive) ||
            !parse_int(toks[3], idx) || !parse_double(toks[4], sz)) {
            return core::make_error(core::ErrorCode::ParseError, "Malformed ASCII CLS row", line);
        }
        b.symbol.font_family = toks[2];
        b.symbol.glyph_index = static_cast<uint32_t>(std::max(0, idx));
        b.symbol.size_in = static_cast<float>(sz);
        if (auto fc = parse_color_string(toks[5])) b.symbol.fill_color = *fc;
        if (toks.size() >= 7) {
            if (auto lc = parse_color_string(toks[6])) b.symbol.line_color = *lc;
        }
        if (toks.size() >= 8) b.name = toks[7];
        out.classes.push_back(std::move(b));
    }
    return out;
}

std::string serialize_cls_json(const ClassedPostFile& cls) {
#if !GS_IO_HAS_JSON
    (void)cls;
    return {};
#else
    json j;
    j["format"] = "cls";
    j["version"] = 1;
    j["binning_method"] = cls.binning_method;
    j["classes"] = json::array();
    for (const auto& b : cls.classes) {
        j["classes"].push_back({
            {"name", b.name},
            {"min_inclusive", b.min_inclusive},
            {"max_exclusive", b.max_exclusive},
            {"symbol_set", b.symbol.font_family},
            {"symbol_index", b.symbol.glyph_index},
            {"size_in", b.symbol.size_in},
            {"fill_rgba", rgba_to_json(b.symbol.fill_color)},
            {"line_rgba", rgba_to_json(b.symbol.line_color)}
        });
    }
    return j.dump(2);
#endif
}

// --- Symbology (.SSUV / .COLORCLASS / .SYMBOLCLASS) --------------------------
core::Result<SymbologyFile> parse_symbology(std::string_view text) {
#if !GS_IO_HAS_JSON
    (void)text;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "nlohmann::json support was not compiled in");
#else
    try {
        const json j = json::parse(text);
        SymbologyFile s;
        s.kind = j.value("kind", std::string("UniqueValues"));
        s.attribute_field = j.value("attribute_field", std::string());
        s.class_method = j.value("class_method", std::string("EqualInterval"));
        for (const auto& b : j.value("bins", json::array())) {
            ClassBin cb;
            cb.name = b.value("name", std::string());
            cb.min_inclusive = b.value("min_inclusive", 0.0);
            cb.max_exclusive = b.value("max_exclusive", 0.0);
            // Backwards-compatible legacy flat fields
            if (b.contains("fill_rgba")) cb.fill.fg_color = rgba_from_json(b["fill_rgba"]);
            if (b.contains("line_rgba")) cb.line.color = rgba_from_json(b["line_rgba"]);
            cb.symbol.glyph_index = b.value("symbol_index", 0u);
            cb.symbol.size_in = b.value("size_in", 0.12f);

            // Full nested symbol / line / fill objects
            if (b.contains("symbol") && b["symbol"].is_object()) {
                const auto& sym = b["symbol"];
                cb.symbol.font_family = sym.value("font_family", cb.symbol.font_family);
                cb.symbol.glyph_index = sym.value("glyph_index", cb.symbol.glyph_index);
                cb.symbol.size_in = sym.value("size_in", cb.symbol.size_in);
                if (sym.contains("fill_color")) cb.symbol.fill_color = rgba_from_json(sym["fill_color"]);
                if (sym.contains("line_color")) cb.symbol.line_color = rgba_from_json(sym["line_color"]);
            }
            if (b.contains("line") && b["line"].is_object()) {
                const auto& ln = b["line"];
                cb.line.pattern_name = ln.value("pattern_name", cb.line.pattern_name);
                if (ln.contains("custom_dashes_in") && ln["custom_dashes_in"].is_array()) {
                    cb.line.custom_dashes_in.clear();
                    for (const auto& d : ln["custom_dashes_in"]) {
                        cb.line.custom_dashes_in.push_back(d.get<float>());
                    }
                }
                if (ln.contains("color")) cb.line.color = rgba_from_json(ln["color"]);
                cb.line.width_in = ln.value("width_in", cb.line.width_in);
                cb.line.start_arrow = ln.value("start_arrow", cb.line.start_arrow);
                cb.line.end_arrow = ln.value("end_arrow", cb.line.end_arrow);
                cb.line.arrow_scale = ln.value("arrow_scale", cb.line.arrow_scale);
            }
            if (b.contains("fill") && b["fill"].is_object()) {
                const auto& fl = b["fill"];
                cb.fill.pattern_name = fl.value("pattern_name", cb.fill.pattern_name);
                if (fl.contains("fg_color")) cb.fill.fg_color = rgba_from_json(fl["fg_color"]);
                if (fl.contains("bg_color")) cb.fill.bg_color = rgba_from_json(fl["bg_color"]);
                cb.fill.bg_opaque = fl.value("bg_opaque", cb.fill.bg_opaque);
                cb.fill.stretch = fl.value("stretch", cb.fill.stretch);
                cb.fill.offset_x = fl.value("offset_x", cb.fill.offset_x);
                cb.fill.offset_y = fl.value("offset_y", cb.fill.offset_y);
                cb.fill.scale_x = fl.value("scale_x", cb.fill.scale_x);
                cb.fill.scale_y = fl.value("scale_y", cb.fill.scale_y);
            }
            s.bins.push_back(std::move(cb));
        }
        return s;
    } catch (const std::exception& e) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid symbology JSON", e.what());
    }
#endif
}

std::string serialize_symbology_json(const SymbologyFile& sym) {
#if !GS_IO_HAS_JSON
    (void)sym;
    return {};
#else
    json j;
    j["version"] = 1;
    j["kind"] = sym.kind;
    j["attribute_field"] = sym.attribute_field;
    j["class_method"] = sym.class_method;
    j["bins"] = json::array();
    for (const auto& b : sym.bins) {
        j["bins"].push_back({
            {"name", b.name},
            {"min_inclusive", b.min_inclusive},
            {"max_exclusive", b.max_exclusive},
            {"fill_rgba", rgba_to_json(b.fill.fg_color)},
            {"line_rgba", rgba_to_json(b.line.color)},
            {"symbol_index", b.symbol.glyph_index},
            {"size_in", b.symbol.size_in},
            {"symbol", {
                {"font_family", b.symbol.font_family},
                {"glyph_index", b.symbol.glyph_index},
                {"size_in", b.symbol.size_in},
                {"fill_color", rgba_to_json(b.symbol.fill_color)},
                {"line_color", rgba_to_json(b.symbol.line_color)}
            }},
            {"line", {
                {"pattern_name", b.line.pattern_name},
                {"custom_dashes_in", b.line.custom_dashes_in},
                {"color", rgba_to_json(b.line.color)},
                {"width_in", b.line.width_in},
                {"start_arrow", b.line.start_arrow},
                {"end_arrow", b.line.end_arrow},
                {"arrow_scale", b.line.arrow_scale}
            }},
            {"fill", {
                {"pattern_name", b.fill.pattern_name},
                {"fg_color", rgba_to_json(b.fill.fg_color)},
                {"bg_color", rgba_to_json(b.fill.bg_color)},
                {"bg_opaque", b.fill.bg_opaque},
                {"stretch", b.fill.stretch},
                {"offset_x", b.fill.offset_x},
                {"offset_y", b.fill.offset_y},
                {"scale_x", b.fill.scale_x},
                {"scale_y", b.fill.scale_y}
            }}
        });
    }
    return j.dump(2);
#endif
}

// --- .LBT Text Template Library ----------------------------------------------
core::Result<std::vector<TextTemplate>> parse_lbt(std::string_view text) {
#if !GS_IO_HAS_JSON
    (void)text;
    return core::make_error(core::ErrorCode::UnsupportedFormat,
                            "nlohmann::json support was not compiled in");
#else
    try {
        const json j = json::parse(text);
        std::vector<TextTemplate> out;
        for (const auto& t : j.at("templates")) {
            TextTemplate tpl;
            tpl.name = t.at("name").get<std::string>();
            tpl.main_symbol_font = t.value("main_symbol_font", std::string("Symbol"));
            tpl.main_symbol_index = t.value("main_symbol_index", 0u);
            for (const auto& s : t.value("strings", json::array())) {
                TemplateStringItem si;
                si.text = s.value("text", std::string("#"));
                si.x = s.value("x", 0.0);
                si.y = s.value("y", 0.0);
                si.align = static_cast<uint8_t>(s.value("align", 0));
                if (s.contains("font") && s["font"].is_object()) {
                    const auto& f = s["font"];
                    si.font.family = f.value("family", si.font.family);
                    si.font.size_pt = f.value("size_pt", si.font.size_pt);
                    if (f.contains("fg_color")) si.font.fg_color = rgba_from_json(f["fg_color"]);
                    if (f.contains("bg_color")) si.font.bg_color = rgba_from_json(f["bg_color"]);
                    si.font.flags = static_cast<uint8_t>(f.value("flags", int(si.font.flags)));
                    si.font.h_align = static_cast<uint8_t>(f.value("h_align", int(si.font.h_align)));
                    si.font.v_align = static_cast<uint8_t>(f.value("v_align", int(si.font.v_align)));
                }
                tpl.strings.push_back(std::move(si));
            }
            for (const auto& l : t.value("lines", json::array())) {
                TemplateLineItem li;
                li.x1 = l.value("x1", 0.0);
                li.y1 = l.value("y1", 0.0);
                li.x2 = l.value("x2", 0.0);
                li.y2 = l.value("y2", 0.0);
                li.extend_mode = l.value("extend_mode", std::string("None"));
                tpl.lines.push_back(std::move(li));
            }
            out.push_back(std::move(tpl));
        }
        return out;
    } catch (const std::exception& e) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid LBT JSON", e.what());
    }
#endif
}

std::string serialize_lbt_json(const std::vector<TextTemplate>& templates) {
#if !GS_IO_HAS_JSON
    (void)templates;
    return {};
#else
    json j;
    j["format"] = "lbt";
    j["version"] = 1;
    j["templates"] = json::array();
    for (const auto& tpl : templates) {
        json jt;
        jt["name"] = tpl.name;
        jt["main_symbol_font"] = tpl.main_symbol_font;
        jt["main_symbol_index"] = tpl.main_symbol_index;
        jt["strings"] = json::array();
        for (const auto& s : tpl.strings) {
            jt["strings"].push_back({
                {"text", s.text},
                {"x", s.x},
                {"y", s.y},
                {"align", s.align},
                {"font", {
                    {"family", s.font.family},
                    {"size_pt", s.font.size_pt},
                    {"fg_color", rgba_to_json(s.font.fg_color)},
                    {"bg_color", rgba_to_json(s.font.bg_color)},
                    {"flags", s.font.flags},
                    {"h_align", s.font.h_align},
                    {"v_align", s.font.v_align}
                }}
            });
        }
        jt["lines"] = json::array();
        for (const auto& l : tpl.lines) {
            jt["lines"].push_back({{"x1", l.x1}, {"y1", l.y1}, {"x2", l.x2}, {"y2", l.y2}, {"extend_mode", l.extend_mode}});
        }
        j["templates"].push_back(std::move(jt));
    }
    return j.dump(2);
#endif
}

// --- Legacy .SET Attribute Parsers (Ch. 33) ----------------------------------
core::Result<core::LineStyle> parse_set_line(std::string_view text) {
    // "Color" "Style" WidthMils
    auto toks = split_quoted(text);
    if (toks.size() < 3) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET line attribute");
    auto c = parse_color_string(toks[0]);
    if (!c) return c.error();
    double mils = 0.0;
    if (!parse_double(toks[2], mils)) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET line width");
    core::LineStyle ls;
    ls.color = *c;
    ls.pattern_name = toks[1];
    ls.width_in = static_cast<float>(mils * 0.001);
    return ls;
}

core::Result<core::FillStyle> parse_set_fill(std::string_view text) {
    // 1 "fgColor" "bgColor" "Pattern" offX offY scaleX scaleY 0 coverage
    auto toks = split_quoted(text);
    if (toks.size() < 10) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET fill attribute");
    auto fg = parse_color_string(toks[1]);
    auto bg = parse_color_string(toks[2]);
    if (!fg) return fg.error();
    if (!bg) return bg.error();
    double ox = 0, oy = 0, sx = 1, sy = 1;
    int cov = 0;
    if (!parse_double(toks[4], ox) || !parse_double(toks[5], oy) ||
        !parse_double(toks[6], sx) || !parse_double(toks[7], sy) || !parse_int(toks[9], cov)) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid .SET fill numeric params");
    }
    core::FillStyle fs;
    fs.fg_color = *fg;
    fs.bg_color = *bg;
    fs.pattern_name = toks[3];
    fs.offset_x = static_cast<float>(ox);
    fs.offset_y = static_cast<float>(oy);
    fs.scale_x = static_cast<float>(sx);
    fs.scale_y = static_cast<float>(sy);
    fs.stretch = (cov != 0);
    return fs;
}

core::Result<core::FontStyle> parse_set_font(std::string_view text) {
    // "FaceName" "Color" StyleBitmask SizePt
    auto toks = split_quoted(text);
    if (toks.size() < 4) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET font attribute");
    auto c = parse_color_string(toks[1]);
    if (!c) return c.error();
    int style = 0;
    double sz = 10.0;
    if (!parse_int(toks[2], style) || !parse_double(toks[3], sz)) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid .SET font style/size");
    }
    core::FontStyle fn;
    fn.family = toks[0];
    fn.fg_color = *c;
    fn.flags = static_cast<uint8_t>(style & 0xF0);
    fn.size_pt = static_cast<float>(sz);
    return fn;
}

core::Result<core::SymbolStyle> parse_set_symbol(std::string_view text) {
    // "SymSet" "FillColor" "LineColor" 0 Index Size
    auto toks = split_quoted(text);
    if (toks.size() < 6) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET symbol attribute");
    auto fc = parse_color_string(toks[1]);
    auto lc = parse_color_string(toks[2]);
    if (!fc) return fc.error();
    if (!lc) return lc.error();
    int idx = 0;
    double sz = 0.12;
    if (!parse_int(toks[4], idx) || !parse_double(toks[5], sz)) {
        return core::make_error(core::ErrorCode::ParseError, "Invalid .SET symbol index/size");
    }
    core::SymbolStyle sym;
    sym.font_family = toks[0];
    sym.fill_color = *fc;
    sym.line_color = *lc;
    sym.glyph_index = static_cast<uint32_t>(std::max(0, idx));
    sym.size_in = static_cast<float>(sz);
    return sym;
}

core::Result<LegacyNumericLabelSet> parse_set_numeric_label(std::string_view text) {
    // 5 Type Digits Style DateFormat TimeFormat "Prefix" "Suffix"
    auto toks = split_quoted(text);
    if (toks.size() < 8) return core::make_error(core::ErrorCode::ParseError, "Invalid .SET numeric label");
    LegacyNumericLabelSet out;
    if (!parse_int(toks[1], out.type) || !parse_int(toks[2], out.digits) ||
        !parse_int(toks[3], out.style) || !parse_int(toks[4], out.date_format) ||
        !parse_int(toks[5], out.time_format)) {
        return core::make_error(core::ErrorCode::ParseError, "Malformed .SET numeric label ints");
    }
    out.prefix = toks[6];
    out.suffix = toks[7];
    return out;
}

std::unordered_map<std::string, std::string> parse_set_file(std::string_view text) {
    std::unordered_map<std::string, std::string> kv;
    std::istringstream iss{std::string(text)};
    std::string line, section;
    while (std::getline(iss, line)) {
        auto sv = trim_sv(line);
        if (sv.empty() || sv.front() == ';' || sv.front() == '#') continue;
        if (sv.front() == '[' && sv.back() == ']') {
            section = std::string(sv.substr(1, sv.size() - 2));
            continue;
        }
        const size_t eq = sv.find('=');
        if (eq != std::string_view::npos) {
            std::string k = std::string(trim_sv(sv.substr(0, eq)));
            if (!section.empty()) k = section + "." + k;
            kv[std::move(k)] = std::string(trim_sv(sv.substr(eq + 1)));
        }
    }
    return kv;
}

// --- .PAT AutoCAD / Surfer Fill-Pattern Library ------------------------------
core::Result<std::vector<PatPattern>> parse_pat(std::string_view text) {
    std::istringstream iss{std::string(text)};
    std::string line;
    std::vector<PatPattern> patterns;
    bool has_active = false;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string_view sv = trim_sv(line);
        if (sv.empty() || sv.front() == ';') continue;

        if (sv.front() == '*') {
            sv.remove_prefix(1);
            const std::size_t comma = sv.find(',');
            PatPattern pat;
            if (comma == std::string_view::npos) {
                pat.name = std::string(trim_sv(sv));
            } else {
                pat.name = std::string(trim_sv(sv.substr(0, comma)));
                pat.description = std::string(trim_sv(sv.substr(comma + 1)));
            }
            if (pat.name.empty()) {
                return core::make_error(core::ErrorCode::ParseError,
                                        "Empty pattern name in .PAT header", line);
            }
            patterns.push_back(std::move(pat));
            has_active = true;
            continue;
        }

        if (!has_active) {
            return core::make_error(core::ErrorCode::ParseError,
                                    "Pattern line encountered before '*name' header in .PAT", line);
        }

        // Strip trailing inline ';' comment on data lines.
        if (const std::size_t semi = sv.find(';'); semi != std::string_view::npos) {
            sv = trim_sv(sv.substr(0, semi));
            if (sv.empty()) continue;
        }

        std::vector<double> nums;
        std::size_t pos = 0;
        while (pos <= sv.size()) {
            const std::size_t comma = sv.find(',', pos);
            const std::string_view tok = trim_sv(
                (comma == std::string_view::npos) ? sv.substr(pos) : sv.substr(pos, comma - pos));
            if (!tok.empty()) {
                double v = 0.0;
                if (!parse_double(tok, v)) {
                    return core::make_error(core::ErrorCode::ParseError,
                                            "Invalid numeric token in .PAT line family",
                                            std::string(tok));
                }
                nums.push_back(v);
            }
            if (comma == std::string_view::npos) break;
            pos = comma + 1;
        }

        if (nums.size() < 5) {
            return core::make_error(core::ErrorCode::ParseError,
                                    ".PAT line family requires at least 5 values "
                                    "(angle, x-origin, y-origin, delta-x, delta-y)",
                                    line);
        }

        PatLineFamily fam;
        fam.angle_deg = nums[0];
        fam.x_origin = nums[1];
        fam.y_origin = nums[2];
        fam.delta_x = nums[3];
        fam.delta_y = nums[4];
        if (nums.size() > 5) {
            fam.dashes.assign(nums.begin() + 5, nums.end());
        }
        patterns.back().lines.push_back(std::move(fam));
    }

    if (patterns.empty()) {
        return core::make_error(core::ErrorCode::ParseError, "No patterns found in .PAT input");
    }
    return patterns;
}

std::string serialize_pat(const std::vector<PatPattern>& patterns) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    for (const auto& pat : patterns) {
        oss << '*' << pat.name;
        if (!pat.description.empty()) {
            oss << ',' << pat.description;
        }
        oss << '\n';
        for (const auto& ln : pat.lines) {
            oss << ln.angle_deg << ", " << ln.x_origin << ", " << ln.y_origin << ", "
                << ln.delta_x << ", " << ln.delta_y;
            for (double d : ln.dashes) {
                oss << ", " << d;
            }
            oss << '\n';
        }
    }
    return oss.str();
}

} // namespace gs::io
