#pragma once
// =============================================================================
//  gs_io/style_codecs.hpp — Style, Colormap, Level, Classification, Defaults &
//  Text Template Codecs (Task T-031, Spec Ch. 8, 9, 10, 29, 33, Doc 04 §5).
//
//  Supports:
//    * .CLR (legacy Surfer ASCII "ColorMap 2 1" + extended JSON)
//    * .LVL (legacy space-delimited "LVL3" ASCII + JSON)
//    * .CLS (Classed Post bins: JSON + legacy ASCII reader)
//    * .SSUV / .COLORCLASS / .SYMBOLCLASS (Base Symbology JSON)
//    * .SET (Legacy Surfer defaults attribute strings + JSON settings)
//    * .LBT (Text Template Library JSON)
// =============================================================================

#include <gs/core/style.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gs::io {

// --- Classed Post (.CLS) & Symbology (.SSUV / .COLORCLASS / .SYMBOLCLASS) ---
struct ClassBin {
    std::string name;
    double min_inclusive{0.0};
    double max_exclusive{0.0};
    core::SymbolStyle symbol;
    core::LineStyle line;
    core::FillStyle fill;
};

struct ClassedPostFile {
    std::string binning_method{"EqualInterval"};
    std::vector<ClassBin> classes;
};

struct SymbologyFile {
    std::string kind{"UniqueValues"}; // "UniqueValues" | "ClassedColors" | "ClassedSymbols"
    std::string attribute_field;
    std::string class_method{"EqualInterval"};
    std::vector<ClassBin> bins;
};

// --- Text Template Library (.LBT) ---
struct TemplateStringItem {
    std::string text;
    double x{0.0}, y{0.0};
    core::FontStyle font;
    uint8_t align{0};
};

struct TemplateLineItem {
    double x1{0.0}, y1{0.0}, x2{0.0}, y2{0.0};
    std::string extend_mode{"None"};
};

struct TextTemplate {
    std::string name;
    std::string main_symbol_font{"Symbol"};
    uint32_t main_symbol_index{0};
    std::vector<TemplateStringItem> strings;
    std::vector<TemplateLineItem> lines;
};

// --- Hatch / Fill Pattern Library (.PAT) ---
struct PatLineFamily {
    double angle_deg{0.0};
    double x_origin{0.0};
    double y_origin{0.0};
    double delta_x{0.0};
    double delta_y{0.0};
    std::vector<double> dashes;  ///< positive = pen down, negative = pen up, 0 = dot
};

struct PatPattern {
    std::string name;
    std::string description;
    std::vector<PatLineFamily> lines;
};

// --- Legacy .SET parsed attributes ---
struct LegacyNumericLabelSet {
    int type{0};         // 0=Fixed, 1=Exp, 2=Compact, 4=Date/Time
    int digits{2};
    int style{0};        // 0=None, 1=Thousands, 2=Abs, 3=Both
    int date_format{0};
    int time_format{0};
    std::string prefix;
    std::string suffix;
};

// Named / "Rxxx Gyyy Bzzz [Aaaa]" color parser & formatter
[[nodiscard]] core::Result<core::ColorRGBA> parse_color_string(std::string_view text);
[[nodiscard]] std::string format_color_rgba(core::ColorRGBA c);

// .CLR (auto-detects ASCII "ColorMap" vs JSON)
[[nodiscard]] core::Result<core::Colormap> parse_clr(std::string_view text,
                                                     std::string* stretch_out = nullptr);
[[nodiscard]] std::string serialize_clr_ascii(const core::Colormap& cmap);
[[nodiscard]] std::string serialize_clr_json(const core::Colormap& cmap,
                                             std::string_view stretch = "None");

// .LVL (auto-detects ASCII "LVL3"/"LVL2" vs JSON)
[[nodiscard]] core::Result<core::LevelTable> parse_lvl(std::string_view text);
[[nodiscard]] std::string serialize_lvl_ascii(const core::LevelTable& table);
[[nodiscard]] std::string serialize_lvl_json(const core::LevelTable& table);

// .CLS (Classed Post)
[[nodiscard]] core::Result<ClassedPostFile> parse_cls(std::string_view text);
[[nodiscard]] std::string serialize_cls_json(const ClassedPostFile& cls);

// .SSUV / .COLORCLASS / .SYMBOLCLASS
[[nodiscard]] core::Result<SymbologyFile> parse_symbology(std::string_view text);
[[nodiscard]] std::string serialize_symbology_json(const SymbologyFile& sym);

// .LBT Text Template Library
[[nodiscard]] core::Result<std::vector<TextTemplate>> parse_lbt(std::string_view text);
[[nodiscard]] std::string serialize_lbt_json(const std::vector<TextTemplate>& templates);

// .PAT AutoCAD / Surfer Fill-Pattern Library
[[nodiscard]] core::Result<std::vector<PatPattern>> parse_pat(std::string_view text);
[[nodiscard]] std::string serialize_pat(const std::vector<PatPattern>& patterns);

// Legacy .SET attribute parsers (Ch. 33)
[[nodiscard]] core::Result<core::LineStyle> parse_set_line(std::string_view text);
[[nodiscard]] core::Result<core::FillStyle> parse_set_fill(std::string_view text);
[[nodiscard]] core::Result<core::FontStyle> parse_set_font(std::string_view text);
[[nodiscard]] core::Result<core::SymbolStyle> parse_set_symbol(std::string_view text);
[[nodiscard]] core::Result<LegacyNumericLabelSet> parse_set_numeric_label(std::string_view text);
[[nodiscard]] std::unordered_map<std::string, std::string> parse_set_file(std::string_view text);

} // namespace gs::io
