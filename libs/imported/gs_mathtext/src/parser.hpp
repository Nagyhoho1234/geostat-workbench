#pragma once
// =============================================================================
//  gs_mathtext/parser.hpp — Appendix B Math-Text markup parser & document model
//  (Task T-012, WS-01B).
//
//  Appendix B "Math Text Instructions" defines a small markup language embedded
//  in plot text strings (titles, axis labels, post labels, text blocks):
//
//    * Every instruction starts with a backslash ("\") and is terminated by a
//      single space, which is consumed and never appears in the rendered text.
//    * Instruction names are case-insensitive (\fs50 == \FS50).
//    * Text properties (typeface, size, colour, weight, style) are changed by
//      instructions and persist until the end of the line or until changed
//      again.  A braced scope "{ ... }" remembers the text properties in effect
//      at "{" and restores them at the matching "}".
//    * Baseline instructions (\upX / \dnX) and position instructions
//      (\spX / \rpX, X = 1..20) are NOT saved/restored by braces — they operate
//      on the same line until explicitly changed.
//    * "\\", "\{" and "\}" produce literal '\', '{' and '}' characters.
//
//  The parser is total (never throws) and lossless: every instruction token
//  keeps the exact source spelling ("raw"), so serialize_mathtext(parse(s))
//  reproduces s verbatim.  Malformed constructs are preserved as Error tokens
//  and reported in MathTextDoc::issues; parse_mathtext_strict() rejects them.
// =============================================================================

#include <gs/core/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gs::mathtext {

// --- Token kinds -------------------------------------------------------------
enum class MathTextKind : uint8_t {
    Text,             // literal text run (escapes already resolved)
    NewLine,          // \n
    Bold,             // \b
    Italic,           // \i
    Underline,        // \ul
    Strike,           // \strike
    Plain,            // \plain (normal weight, no italics/underline/strike)
    FontFace,         // \f"X"            text = face name (case sensitive)
    FontScale,        // \fsX             value = percent of current size
    ColorName,        // \red, \blue ...  text = lowercase name, color filled
    ColorChannel,     // \rgbrX ...       text = "rgbr"|"rgbg"|"rgbb"|"rgba",
                      //                  value = 0..255
    ColorRGBA,        // \color (r,g,b,a) color filled
    BaselineUp,       // \upX             value = percent of current font size
    BaselineDown,     // \dnX             value = percent of current font size
    SavePosition,     // \spX             value = 1..20
    RestorePosition,  // \rpX             value = 1..20
    AnsiChar,         // \aX              value = 0..255
    Date,             // \date
    Time,             // \time
    DateTime,         // \dt("format")    text = format string
    ScopeOpen,        // {
    ScopeClose,       // }
    Error             // malformed / unknown instruction (preserved via raw)
};

// --- Token -------------------------------------------------------------------
struct MathTextToken {
    MathTextKind kind{MathTextKind::Text};
    std::string text;                 // payload (text run, face, name, format)
    std::string raw;                  // exact source spelling for instructions
    int value{0};                     // numeric argument
    core::ColorRGBA color{0, 0, 0, 255};
    bool has_color{false};
};

// --- Parse diagnostic --------------------------------------------------------
struct MathTextIssue {
    std::size_t offset{0};            // byte offset in the source string
    std::string message;
};

// --- Document ----------------------------------------------------------------
struct MathTextDoc {
    std::vector<MathTextToken> tokens;
    std::vector<MathTextIssue> issues;

    [[nodiscard]] bool ok() const noexcept { return issues.empty(); }
    [[nodiscard]] bool empty() const noexcept { return tokens.empty(); }
};

// Parses Appendix B math-text markup.  Never throws; malformed instructions are
// recorded as Error tokens and in `issues` while remaining losslessly skippable.
[[nodiscard]] MathTextDoc parse_mathtext(std::string_view src);

// Same parser, but returns ErrorCode::ParseError when any issue was recorded.
[[nodiscard]] core::Result<MathTextDoc> parse_mathtext_strict(std::string_view src);

// --- Effective style / state evaluation --------------------------------------
// Layout code (T-013) walks the token list through MathTextStateMachine to
// obtain the style, baseline shift and saved positions in effect for each
// token.  Braces restore ONLY the text properties (MathTextStyle); baseline
// shift and saved positions are preserved across scope boundaries.

struct MathTextStyle {
    std::string font_family{"Arial"};
    double size_scale{1.0};           // cumulative multiplier of base size
    core::ColorRGBA color{0, 0, 0, 255};
    bool bold{false};
    bool italic{false};
    bool underline{false};
    bool strike{false};

    [[nodiscard]] bool operator==(const MathTextStyle&) const = default;
};

inline constexpr std::size_t kMathTextMaxPositions = 20;

struct MathTextState {
    MathTextStyle style;
    // Baseline offset in em of the base font, positive = up (superscript).
    // \upX adds  (X/100) * style.size_scale
    // \dnX adds -(X/100) * style.size_scale
    double baseline_shift{0.0};
    std::array<double, kMathTextMaxPositions> saved_baseline{};
    std::array<bool, kMathTextMaxPositions> saved_valid{};
};

class MathTextStateMachine {
public:
    MathTextStateMachine();
    explicit MathTextStateMachine(const MathTextStyle& base);

    // Applies one token.  Text/NewLine/AnsiChar/Date/Time/DateTime/Error and
    // ScopeOpen/ScopeClose leave baseline_shift untouched (ScopeOpen/Close only
    // push/pop text properties).
    void apply(const MathTextToken& token);
    void apply(const MathTextDoc& doc);

    // Resets line-local positioning (baseline shift and saved \sp/\rp slots)
    // at a \n line break while preserving active text styles and open scopes.
    void reset_line_position() noexcept;

    [[nodiscard]] const MathTextState& state() const noexcept { return state_; }

private:
    MathTextState state_;
    std::vector<MathTextStyle> scopes_;
};

// Colour table for the nine named colour instructions.
[[nodiscard]] core::ColorRGBA math_text_named_color(std::string_view name) noexcept;

}  // namespace gs::mathtext
