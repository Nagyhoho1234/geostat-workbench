// =============================================================================
//  gs_mathtext/templates.cpp — .LBT nestable text template parser, serializer
//  and recursive layout engine (Task T-013, Spec Ch. 28, Doc 04 §5.6).
// =============================================================================

#include "templates.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>
#include <exception>
#include <string_view>

namespace gs::mathtext {

using json = nlohmann::json;

namespace {

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] LbtExtendMode parse_extend_mode(const json& j) {
    if (j.is_number_integer()) {
        const int v = j.get<int>();
        if (v >= 0 && v <= 4) return static_cast<LbtExtendMode>(v);
    } else if (j.is_string()) {
        const std::string s = to_lower_ascii(j.get<std::string>());
        if (s == "right") return LbtExtendMode::Right;
        if (s == "left") return LbtExtendMode::Left;
        if (s == "top") return LbtExtendMode::Top;
        if (s == "bottom") return LbtExtendMode::Bottom;
    }
    return LbtExtendMode::None;
}

[[nodiscard]] std::string extend_mode_name(LbtExtendMode mode) {
    switch (mode) {
        case LbtExtendMode::Right: return "right";
        case LbtExtendMode::Left: return "left";
        case LbtExtendMode::Top: return "top";
        case LbtExtendMode::Bottom: return "bottom";
        case LbtExtendMode::None:
        default: return "none";
    }
}

[[nodiscard]] core::ColorRGBA parse_color(const json& j, core::ColorRGBA fallback) {
    if (j.is_array() && j.size() >= 3) {
        core::ColorRGBA c = fallback;
        c.r = static_cast<uint8_t>(std::clamp(j[0].get<int>(), 0, 255));
        c.g = static_cast<uint8_t>(std::clamp(j[1].get<int>(), 0, 255));
        c.b = static_cast<uint8_t>(std::clamp(j[2].get<int>(), 0, 255));
        if (j.size() >= 4) c.a = static_cast<uint8_t>(std::clamp(j[3].get<int>(), 0, 255));
        return c;
    }
    if (j.is_object()) {
        core::ColorRGBA c = fallback;
        if (j.contains("r")) c.r = static_cast<uint8_t>(std::clamp(j["r"].get<int>(), 0, 255));
        if (j.contains("g")) c.g = static_cast<uint8_t>(std::clamp(j["g"].get<int>(), 0, 255));
        if (j.contains("b")) c.b = static_cast<uint8_t>(std::clamp(j["b"].get<int>(), 0, 255));
        if (j.contains("a")) c.a = static_cast<uint8_t>(std::clamp(j["a"].get<int>(), 0, 255));
        return c;
    }
    return fallback;
}

[[nodiscard]] MathTextStyle parse_font_style(const json& j, const MathTextStyle& base) {
    MathTextStyle st = base;
    if (j.is_string()) {
        st.font_family = j.get<std::string>();
    } else if (j.is_object()) {
        if (j.contains("family") && j["family"].is_string()) {
            st.font_family = j["family"].get<std::string>();
        } else if (j.contains("typeface") && j["typeface"].is_string()) {
            st.font_family = j["typeface"].get<std::string>();
        }
        if (j.contains("bold") && j["bold"].is_boolean()) st.bold = j["bold"].get<bool>();
        if (j.contains("italic") && j["italic"].is_boolean()) st.italic = j["italic"].get<bool>();
        if (j.contains("underline") && j["underline"].is_boolean()) {
            st.underline = j["underline"].get<bool>();
        }
        if (j.contains("strikethrough") && j["strikethrough"].is_boolean()) {
            st.strike = j["strikethrough"].get<bool>();
        } else if (j.contains("strike") && j["strike"].is_boolean()) {
            st.strike = j["strike"].get<bool>();
        }
        if (j.contains("size_scale") && j["size_scale"].is_number()) {
            st.size_scale = j["size_scale"].get<double>();
        }
        if (j.contains("color")) {
            st.color = parse_color(j["color"], st.color);
        }
    }
    return st;
}

[[nodiscard]] json serialize_font_style(const MathTextStyle& st) {
    return json{
        {"family", st.font_family},
        {"bold", st.bold},
        {"italic", st.italic},
        {"underline", st.underline},
        {"strikethrough", st.strike},
        {"size_scale", st.size_scale},
        {"color", json::array({st.color.r, st.color.g, st.color.b, st.color.a})},
    };
}

// Map LbtAlign's (h, v) bit encoding to MathTextLayoutOptions's (h_align, v_align).
// LbtAlign: h: 0=Left, 1=Center, 2=Right; v: 0=Top, 1=Center, 2=Bottom, 3=Baseline.
// MathTextLayoutOptions: h: 0=Left, 1=Center, 2=Right; v: 0=Top, 1=Baseline, 2=Bottom, 3=Center.
void apply_lbt_align(LbtAlign align, uint8_t& out_h, uint8_t& out_v) noexcept {
    const uint8_t h = lbt_h_align(align);
    const uint8_t v = lbt_v_align(align);
    // Note: LbtAlign::CenterBaseline has raw value 3 (h=3, v=0); treat h==3 as Center+Baseline.
    if (align == LbtAlign::CenterBaseline) {
        out_h = 1;
        out_v = 1;  // Baseline
        return;
    }
    out_h = (h <= 2) ? h : 0;
    switch (v) {
        case 0: out_v = 0; break;  // Top
        case 1: out_v = 3; break;  // Center
        case 2: out_v = 2; break;  // Bottom
        case 3: out_v = 1; break;  // Baseline
        default: out_v = 0; break;
    }
}

void expand_bbox(LayoutBox& acc, bool& has_any, const LayoutBox& b) noexcept {
    if (!has_any) {
        acc = b;
        has_any = true;
    } else {
        acc = union_box(acc, b);
    }
}

// Detect inline template reference "{{name}}" or "<name>" when the whole string
// is a single reference to a template present in `library`.
[[nodiscard]] std::string_view detect_inline_template_ref(std::string_view text,
                                                          const LbtLibrary& library) noexcept {
    if (text.size() >= 4 && text.starts_with("{{") && text.ends_with("}}")) {
        std::string_view inner = text.substr(2, text.size() - 4);
        if (library.find(inner) != nullptr) return inner;
    }
    if (text.size() >= 3 && text.front() == '<' && text.back() == '>') {
        std::string_view inner = text.substr(1, text.size() - 2);
        if (library.find(inner) != nullptr) return inner;
    }
    return {};
}

[[nodiscard]] TemplateLayout layout_template_impl(const LbtTemplate& tmpl,
                                                  const LbtLibrary& library,
                                                  const TemplateLayoutOptions& options,
                                                  std::size_t depth) {
    TemplateLayout out;
    const FontMetrics& metrics =
        options.metrics ? *options.metrics : default_font_metrics();
    const double scale =
        (std::isfinite(options.unit_scale) && options.unit_scale > 0.0)
            ? options.unit_scale
            : 1.0;

    bool has_content_box = false;
    LayoutBox content_box{};

    // 1. Optional main symbol glyph at origin (0, 0).
    if (options.render_main_symbol && tmpl.main_symbol_index > 0) {
        MathTextStyle sym_style = options.base_style;
        if (!tmpl.main_symbol_font.empty()) {
            sym_style.font_family = tmpl.main_symbol_font;
        }
        const char32_t cp = static_cast<char32_t>(tmpl.main_symbol_index + 32u);
        const double sz =
            (options.font_size_pt > 0.0 ? options.font_size_pt : 10.0) *
            sym_style.size_scale * scale;
        const GlyphMetric gm = metrics.glyph(cp, sym_style);

        GlyphPlacement gp;
        gp.code_point = cp;
        gp.utf8 = encode_utf8(cp);
        gp.style = sym_style;
        gp.x = 0.0;
        gp.y = 0.0;
        gp.advance = gm.advance_em * sz;
        gp.ascent = gm.ascent_em * sz;
        gp.descent = gm.descent_em * sz;
        gp.line = 0;
        gp.field_index = -1;
        gp.main_symbol = true;

        expand_bbox(content_box, has_content_box, gp.bbox());
        out.main_symbol_glyphs.push_back(gp);
        out.text.glyphs.push_back(std::move(gp));
    }

    // 2. Lay out every string field (and any nested template references).
    out.fields.reserve(tmpl.strings.size());
    for (std::size_t fi = 0; fi < tmpl.strings.size(); ++fi) {
        const LbtStringField& f = tmpl.strings[fi];
        LbtFieldLayout fl;
        fl.field_index = fi;
        fl.first_glyph = out.text.glyphs.size();
        fl.first_line = out.text.decorations.size();

        bool field_has_box = false;
        LayoutBox field_box{};

        const double ox = f.x * scale;
        const double oy = f.y * scale;

        // Check if `f.text` is itself an inline reference to a template in `library`.
        std::string nested_name = f.template_name;
        std::string_view literal_text = f.text;
        if (nested_name.empty()) {
            const std::string_view inline_ref = detect_inline_template_ref(f.text, library);
            if (!inline_ref.empty()) {
                nested_name = std::string(inline_ref);
                literal_text = {};
            }
        }

        // 2a. Direct math-text content.
        if (!literal_text.empty()) {
            MathTextLayoutOptions mopts;
            mopts.font_size_pt =
                (f.font_size_pt > 0.0 ? f.font_size_pt : options.font_size_pt) * scale;
            mopts.base_style = f.font;
            if (mopts.base_style.font_family.empty()) {
                mopts.base_style.font_family = options.base_style.font_family;
            }
            mopts.metrics = &metrics;
            apply_lbt_align(f.align, mopts.h_align, mopts.v_align);

            MathTextLayout ml = layout_mathtext(literal_text, mopts);
            translate_layout(ml, ox, oy);

            for (GlyphPlacement& g : ml.glyphs) {
                g.field_index = static_cast<int>(fi);
                expand_bbox(field_box, field_has_box, g.bbox());
                expand_bbox(content_box, has_content_box, g.bbox());
                out.text.glyphs.push_back(std::move(g));
            }
            for (LineSegment& seg : ml.decorations) {
                expand_bbox(field_box, field_has_box, seg.bbox());
                expand_bbox(content_box, has_content_box, seg.bbox());
                out.text.decorations.push_back(std::move(seg));
            }
        }

        // 2b. Recursive nested template reference.
        if (!nested_name.empty()) {
            fl.template_name = nested_name;
            if (depth >= options.max_depth) {
                out.truncated = true;
            } else if (const LbtTemplate* sub = library.find(nested_name); sub == nullptr) {
                out.truncated = true;
            } else {
                TemplateLayoutOptions sub_opts = options;
                if (f.font_size_pt > 0.0) sub_opts.font_size_pt = f.font_size_pt;
                TemplateLayout sub_layout =
                    layout_template_impl(*sub, library, sub_opts, depth + 1);
                if (sub_layout.truncated) out.truncated = true;

                const double sub_dx = (f.x + f.sub_x) * scale;
                const double sub_dy = (f.y + f.sub_y) * scale;
                translate_layout(sub_layout.text, sub_dx, sub_dy);

                for (GlyphPlacement& g : sub_layout.text.glyphs) {
                    g.field_index = static_cast<int>(fi);
                    g.main_symbol = false;
                    expand_bbox(field_box, field_has_box, g.bbox());
                    expand_bbox(content_box, has_content_box, g.bbox());
                    out.text.glyphs.push_back(std::move(g));
                }
                for (LineSegment& seg : sub_layout.text.decorations) {
                    expand_bbox(field_box, field_has_box, seg.bbox());
                    expand_bbox(content_box, has_content_box, seg.bbox());
                    out.text.decorations.push_back(std::move(seg));
                }
            }
        }

        fl.glyph_count = out.text.glyphs.size() - fl.first_glyph;
        fl.line_count = out.text.decorations.size() - fl.first_line;
        fl.bbox = field_has_box ? field_box : LayoutBox{};
        out.fields.push_back(std::move(fl));
    }

    // 3. Emit template structural lines, applying extend_mode against content_box.
    bool has_total_box = has_content_box;
    LayoutBox total_box = content_box;

    for (const LbtLine& l : tmpl.lines) {
        LineSegment seg;
        seg.kind = SegmentKind::TemplateLine;
        seg.x1 = l.x1 * scale;
        seg.y1 = l.y1 * scale;
        seg.x2 = l.x2 * scale;
        seg.y2 = l.y2 * scale;
        seg.thickness = std::max(0.0, l.thickness) * scale;
        seg.color = l.color;
        seg.extend_mode = static_cast<uint8_t>(l.extend_mode);

        if (has_content_box) {
            switch (l.extend_mode) {
                case LbtExtendMode::Right:
                    seg.x2 = std::max(seg.x2, content_box.xmax);
                    break;
                case LbtExtendMode::Left:
                    seg.x1 = std::min(seg.x1, content_box.xmin);
                    break;
                case LbtExtendMode::Top:
                    seg.y2 = std::max(seg.y2, content_box.ymax);
                    break;
                case LbtExtendMode::Bottom:
                    seg.y1 = std::min(seg.y1, content_box.ymin);
                    break;
                case LbtExtendMode::None:
                default:
                    break;
            }
        }

        expand_bbox(total_box, has_total_box, seg.bbox());
        out.text.decorations.push_back(seg);
    }

    // 4. Finalize bounding boxes and summary line.
    if (has_total_box) {
        out.bbox = total_box;
        out.width = total_box.width();
        out.height = total_box.height();
        out.text.bbox = total_box;
        out.text.width = total_box.width();
        out.text.height = total_box.height();
    }

    MathTextLine summary_line;
    summary_line.first_glyph = 0;
    summary_line.glyph_count = out.text.glyphs.size();
    summary_line.baseline_y = 0.0;
    summary_line.xmin = out.bbox.xmin;
    summary_line.xmax = out.bbox.xmax;
    summary_line.ascent = std::max(0.0, out.bbox.ymax);
    summary_line.descent = std::max(0.0, -out.bbox.ymin);
    summary_line.bbox = out.bbox;
    out.text.lines.push_back(summary_line);

    return out;
}

}  // namespace

// =============================================================================
//  LbtLibrary
// =============================================================================

const LbtTemplate* LbtLibrary::find(std::string_view name) const noexcept {
    for (const LbtTemplate& t : templates) {
        if (t.name == name) return &t;
    }
    return nullptr;
}

// =============================================================================
//  .lbt.json Parsing & Serialization (Doc 04 §5.6)
// =============================================================================

core::Result<LbtLibrary> parse_lbt_json(std::string_view json_str) {
    json root;
    try {
        root = json::parse(json_str.begin(), json_str.end());
    } catch (const std::exception& e) {
        return core::make_error(core::ErrorCode::ParseError,
                                     "failed to parse .lbt.json", e.what());
    }

    const json* arr = nullptr;
    if (root.is_array()) {
        arr = &root;
    } else if (root.is_object() && root.contains("templates") &&
               root["templates"].is_array()) {
        arr = &root["templates"];
    } else if (root.is_object() && root.contains("name")) {
        // Single-template object convenience
        LbtLibrary lib;
        json wrapped = json::array({root});
        return parse_lbt_json(wrapped.dump());
    } else {
        return core::make_error(core::ErrorCode::ParseError,
                                     "expected JSON array or {templates: [...]} object");
    }

    LbtLibrary lib;
    lib.templates.reserve(arr->size());

    for (std::size_t ti = 0; ti < arr->size(); ++ti) {
        const json& jt = (*arr)[ti];
        if (!jt.is_object()) {
            return core::make_error(core::ErrorCode::ParseError,
                                         "template entry must be a JSON object",
                                         "index " + std::to_string(ti));
        }

        LbtTemplate t;
        if (jt.contains("name") && jt["name"].is_string()) {
            t.name = jt["name"].get<std::string>();
        }
        if (t.name.empty()) {
            return core::make_error(core::ErrorCode::ParseError,
                                         "template missing non-empty 'name'",
                                         "index " + std::to_string(ti));
        }
        if (jt.contains("main_symbol_font") && jt["main_symbol_font"].is_string()) {
            t.main_symbol_font = jt["main_symbol_font"].get<std::string>();
        }
        if (jt.contains("main_symbol_index") && jt["main_symbol_index"].is_number_integer()) {
            const int idx = jt["main_symbol_index"].get<int>();
            t.main_symbol_index = idx > 0 ? static_cast<uint32_t>(idx) : 0u;
        }

        if (jt.contains("strings")) {
            if (!jt["strings"].is_array()) {
                return core::make_error(core::ErrorCode::ParseError,
                                             "'strings' must be a JSON array", t.name);
            }
            for (const json& js : jt["strings"]) {
                if (!js.is_object()) {
                    return core::make_error(core::ErrorCode::ParseError,
                                                 "string field must be a JSON object", t.name);
                }
                LbtStringField f;
                if (js.contains("text") && js["text"].is_string()) {
                    f.text = js["text"].get<std::string>();
                }
                if (js.contains("x") && js["x"].is_number()) f.x = js["x"].get<double>();
                if (js.contains("y") && js["y"].is_number()) f.y = js["y"].get<double>();
                if (js.contains("font")) f.font = parse_font_style(js["font"], f.font);
                if (js.contains("font_size_pt") && js["font_size_pt"].is_number()) {
                    f.font_size_pt = js["font_size_pt"].get<double>();
                }
                if (js.contains("align") && js["align"].is_number_integer()) {
                    f.align = static_cast<LbtAlign>(js["align"].get<int>() & 0x0F);
                }
                if (js.contains("template") && js["template"].is_string()) {
                    f.template_name = js["template"].get<std::string>();
                }
                if (js.contains("sub_x") && js["sub_x"].is_number()) {
                    f.sub_x = js["sub_x"].get<double>();
                }
                if (js.contains("sub_y") && js["sub_y"].is_number()) {
                    f.sub_y = js["sub_y"].get<double>();
                }
                t.strings.push_back(std::move(f));
            }
        }

        if (jt.contains("lines")) {
            if (!jt["lines"].is_array()) {
                return core::make_error(core::ErrorCode::ParseError,
                                             "'lines' must be a JSON array", t.name);
            }
            for (const json& jl : jt["lines"]) {
                if (!jl.is_object()) {
                    return core::make_error(core::ErrorCode::ParseError,
                                                 "line entry must be a JSON object", t.name);
                }
                LbtLine l;
                if (jl.contains("x1") && jl["x1"].is_number()) l.x1 = jl["x1"].get<double>();
                if (jl.contains("y1") && jl["y1"].is_number()) l.y1 = jl["y1"].get<double>();
                if (jl.contains("x2") && jl["x2"].is_number()) l.x2 = jl["x2"].get<double>();
                if (jl.contains("y2") && jl["y2"].is_number()) l.y2 = jl["y2"].get<double>();
                if (jl.contains("extend_mode")) {
                    l.extend_mode = parse_extend_mode(jl["extend_mode"]);
                }
                if (jl.contains("thickness") && jl["thickness"].is_number()) {
                    l.thickness = jl["thickness"].get<double>();
                }
                if (jl.contains("color")) {
                    l.color = parse_color(jl["color"], l.color);
                }
                t.lines.push_back(std::move(l));
            }
        }

        lib.templates.push_back(std::move(t));
    }

    return lib;
}

std::string serialize_lbt_json(const LbtLibrary& library) {
    json arr = json::array();
    for (const LbtTemplate& t : library.templates) {
        json strings = json::array();
        for (const LbtStringField& f : t.strings) {
            json jf{
                {"text", f.text},
                {"x", f.x},
                {"y", f.y},
                {"font", serialize_font_style(f.font)},
                {"font_size_pt", f.font_size_pt},
                {"align", static_cast<int>(f.align)},
            };
            if (!f.template_name.empty()) {
                jf["template"] = f.template_name;
                jf["sub_x"] = f.sub_x;
                jf["sub_y"] = f.sub_y;
            }
            strings.push_back(std::move(jf));
        }

        json lines = json::array();
        for (const LbtLine& l : t.lines) {
            lines.push_back(json{
                {"x1", l.x1},
                {"y1", l.y1},
                {"x2", l.x2},
                {"y2", l.y2},
                {"extend_mode", extend_mode_name(l.extend_mode)},
                {"thickness", l.thickness},
                {"color", json::array({l.color.r, l.color.g, l.color.b, l.color.a})},
            });
        }

        arr.push_back(json{
            {"name", t.name},
            {"main_symbol_font", t.main_symbol_font},
            {"main_symbol_index", t.main_symbol_index},
            {"strings", std::move(strings)},
            {"lines", std::move(lines)},
        });
    }

    return json{{"templates", std::move(arr)}}.dump(2);
}

// =============================================================================
//  Layout entry points
// =============================================================================

core::Result<TemplateLayout> layout_template(const LbtLibrary& library,
                                             std::string_view name,
                                             const TemplateLayoutOptions& options) {
    const LbtTemplate* tmpl = library.find(name);
    if (tmpl == nullptr) {
        return core::make_error(core::ErrorCode::InvalidArgument,
                                     "template not found in library", std::string(name));
    }
    return layout_template_impl(*tmpl, library, options, 0);
}

TemplateLayout layout_template(const LbtTemplate& tmpl,
                               const LbtLibrary& library,
                               const TemplateLayoutOptions& options) {
    return layout_template_impl(tmpl, library, options, 0);
}

TemplateLayout layout_template(const LbtTemplate& tmpl,
                               const TemplateLayoutOptions& options) {
    static const LbtLibrary kEmptyLibrary{};
    return layout_template_impl(tmpl, kEmptyLibrary, options, 0);
}

}  // namespace gs::mathtext
