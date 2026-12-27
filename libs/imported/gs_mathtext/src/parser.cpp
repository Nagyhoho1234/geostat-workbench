// =============================================================================
//  gs_mathtext/parser.cpp — Appendix B Math-Text markup parser (Task T-012).
//
//  Total, lossless tokenizer of the Appendix B instruction set.  Every
//  instruction token records its exact source spelling in `raw` (including the
//  terminating space), so serialize_mathtext(parse_mathtext(s)) == s for any
//  input.  Malformed constructs become Error tokens and are reported through
//  MathTextDoc::issues (see parse_mathtext_strict).
// =============================================================================

#include "parser.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace gs::mathtext {
namespace {

// Ordered longest-first so the lookup prefers the longest instruction name
// that matches at the current position.
constexpr std::array<std::string_view, 30> kInstructionNames = {
    "magenta",
    "strike", "yellow",
    "color", "plain", "black", "white", "green",
    "rgbr", "rgbg", "rgbb", "rgba", "cyan", "blue", "gray", "date", "time",
    "red",
    "fs", "dt", "dn", "up", "sp", "rp", "ul",
    "a", "b", "i", "f", "n"
};

[[nodiscard]] bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }
[[nodiscard]] char lower_char(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower_char(a[i]) != lower_char(b[i])) return false;
    }
    return true;
}

class Parser {
public:
    explicit Parser(std::string_view src) : src_(src) {}

    MathTextDoc run() {
        std::string pending;  // current literal text run
        auto flush_text = [&]() {
            if (!pending.empty()) {
                MathTextToken t;
                t.kind = MathTextKind::Text;
                t.text = std::move(pending);
                pending.clear();
                doc_.tokens.push_back(std::move(t));
            }
        };

        std::size_t i = 0;
        const std::size_t n = src_.size();
        while (i < n) {
            const char c = src_[i];
            if (c == '{') {
                flush_text();
                MathTextToken t;
                t.kind = MathTextKind::ScopeOpen;
                t.raw = "{";
                doc_.tokens.push_back(std::move(t));
                ++i;
            } else if (c == '}') {
                flush_text();
                MathTextToken t;
                t.kind = MathTextKind::ScopeClose;
                t.raw = "}";
                doc_.tokens.push_back(std::move(t));
                ++i;
            } else if (c == '\\') {
                // Escaped literal characters: "\\" -> '\', "\{" -> '{', "\}" -> '}'.
                if (i + 1 < n && (src_[i + 1] == '\\' || src_[i + 1] == '{' || src_[i + 1] == '}')) {
                    pending.push_back(src_[i + 1]);
                    i += 2;
                    continue;
                }
                flush_text();
                i = parse_instruction(i);
            } else {
                pending.push_back(c);
                ++i;
            }
        }
        flush_text();
        return std::move(doc_);
    }

private:
    void issue(std::size_t offset, std::string message) {
        doc_.issues.push_back(MathTextIssue{offset, std::move(message)});
    }

    // Consumes an optional single terminating space.  A missing terminator is
    // tolerated (end of input) or recorded as an issue (followed by other text).
    std::size_t consume_terminator(std::size_t pos, std::size_t start) {
        if (pos >= src_.size()) return pos;
        if (src_[pos] == ' ') return pos + 1;
        // Unclosed quoted/format constructs may have swallowed up to the end.
        issue(start, "instruction is not terminated by a space");
        return pos;
    }

    // Consumes up to and including the next space (or end of input), for
    // malformed instructions whose structure cannot be recovered.
    std::size_t skip_to_terminator(std::size_t pos) const noexcept {
        while (pos < src_.size() && src_[pos] != ' ') ++pos;
        if (pos < src_.size() && src_[pos] == ' ') ++pos;
        return pos;
    }

    MathTextToken make_error(std::size_t start, std::size_t end, std::string message) {
        MathTextToken t;
        t.kind = MathTextKind::Error;
        t.raw = std::string(src_.substr(start, end - start));
        issue(start, std::move(message));
        return t;
    }

    // Reads a non-negative decimal integer at `pos`; returns false if no digit
    // is present or the value exceeds `max_value`.
    bool read_uint(std::size_t& pos, int max_value, int& out) const noexcept {
        const std::size_t n = src_.size();
        if (pos >= n || !is_digit(src_[pos])) return false;
        long long v = 0;
        while (pos < n && is_digit(src_[pos])) {
            v = v * 10 + (src_[pos] - '0');
            if (v > max_value) return false;
            ++pos;
        }
        out = static_cast<int>(v);
        return true;
    }

    // Reads "name<digits>" argument, validating the range.
    std::size_t parse_numeric(std::size_t start, std::size_t pos, std::string_view name,
                              MathTextKind kind, int min_value, int max_value) {
        int value = -1;
        if (!read_uint(pos, max_value, value) || value < min_value) {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(
                start, end,
                "invalid numeric argument for \\" + std::string(name) + " instruction"));
            return end;
        }
        MathTextToken t;
        t.kind = kind;
        t.value = value;
        pos = consume_terminator(pos, start);
        t.raw = std::string(src_.substr(start, pos - start));
        doc_.tokens.push_back(std::move(t));
        return pos;
    }

    std::size_t parse_font_face(std::size_t start, std::size_t pos) {
        const std::size_t n = src_.size();
        if (pos >= n || src_[pos] != '"') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\f instruction requires a quoted typeface name"));
            return end;
        }
        const std::size_t open = pos;
        const std::size_t close = src_.find('"', open + 1);
        if (close == std::string_view::npos) {
            doc_.tokens.push_back(make_error(start, n, "unterminated typeface name in \\f instruction"));
            return n;
        }
        const std::string face(src_.substr(open + 1, close - open - 1));
        pos = consume_terminator(close + 1, start);
        MathTextToken t;
        t.kind = MathTextKind::FontFace;
        t.text = face;
        t.raw = std::string(src_.substr(start, pos - start));
        if (face.empty()) issue(start, "empty typeface name in \\f instruction");
        doc_.tokens.push_back(std::move(t));
        return pos;
    }

    std::size_t parse_color(std::size_t start, std::size_t pos) {
        const std::size_t n = src_.size();
        while (pos < n && src_[pos] == ' ') ++pos;
        if (pos >= n || src_[pos] != '(') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\color instruction requires (r,g,b,a)"));
            return end;
        }
        ++pos;
        std::array<int, 4> comps{0, 0, 0, 255};
        for (std::size_t k = 0; k < 4; ++k) {
            while (pos < n && src_[pos] == ' ') ++pos;
            if (!read_uint(pos, 255, comps[k])) {
                const std::size_t end = skip_to_terminator(pos);
                doc_.tokens.push_back(make_error(start, end, "invalid component in \\color instruction"));
                return end;
            }
            while (pos < n && src_[pos] == ' ') ++pos;
            if (k < 3) {
                if (pos >= n || src_[pos] != ',') {
                    const std::size_t end = skip_to_terminator(pos);
                    doc_.tokens.push_back(make_error(start, end, "\\color instruction requires four components"));
                    return end;
                }
                ++pos;
            }
        }
        if (pos >= n || src_[pos] != ')') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\color instruction is missing ')'"));
            return end;
        }
        ++pos;
        pos = consume_terminator(pos, start);
        MathTextToken t;
        t.kind = MathTextKind::ColorRGBA;
        t.color = core::ColorRGBA{static_cast<uint8_t>(comps[0]), static_cast<uint8_t>(comps[1]),
                                  static_cast<uint8_t>(comps[2]), static_cast<uint8_t>(comps[3])};
        t.has_color = true;
        t.raw = std::string(src_.substr(start, pos - start));
        doc_.tokens.push_back(std::move(t));
        return pos;
    }

    std::size_t parse_datetime(std::size_t start, std::size_t pos) {
        const std::size_t n = src_.size();
        while (pos < n && src_[pos] == ' ') ++pos;
        if (pos >= n || src_[pos] != '(') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\dt instruction requires (\"format\")"));
            return end;
        }
        ++pos;
        while (pos < n && src_[pos] == ' ') ++pos;
        if (pos >= n || src_[pos] != '"') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\dt instruction requires a quoted format string"));
            return end;
        }
        const std::size_t open = pos;
        const std::size_t close = src_.find('"', open + 1);
        if (close == std::string_view::npos) {
            doc_.tokens.push_back(make_error(start, n, "unterminated format string in \\dt instruction"));
            return n;
        }
        std::string fmt(src_.substr(open + 1, close - open - 1));
        pos = close + 1;
        while (pos < n && src_[pos] == ' ') ++pos;
        if (pos >= n || src_[pos] != ')') {
            const std::size_t end = skip_to_terminator(pos);
            doc_.tokens.push_back(make_error(start, end, "\\dt instruction is missing ')'"));
            return end;
        }
        ++pos;
        pos = consume_terminator(pos, start);
        MathTextToken t;
        t.kind = MathTextKind::DateTime;
        t.text = std::move(fmt);
        t.raw = std::string(src_.substr(start, pos - start));
        doc_.tokens.push_back(std::move(t));
        return pos;
    }

    // Parses one instruction starting at the backslash at `start`; returns the
    // position of the next character after the instruction (and its terminator).
    std::size_t parse_instruction(std::size_t start) {
        const std::size_t n = src_.size();
        const std::size_t after_bs = start + 1;

        // Longest known instruction name matching at after_bs (case-insensitive).
        std::string_view matched;
        for (std::string_view candidate : kInstructionNames) {
            if (after_bs + candidate.size() > n) continue;
            if (iequals(src_.substr(after_bs, candidate.size()), candidate)) {
                matched = candidate;
                break;
            }
        }
        if (matched.empty()) {
            // Consume the backslash plus any characters up to the next space.
            std::size_t end = after_bs;
            while (end < n && src_[end] != ' ') ++end;
            if (end < n && src_[end] == ' ') ++end;
            doc_.tokens.push_back(make_error(
                start, end,
                std::string("unknown math-text instruction: ") +
                    std::string(src_.substr(start, end - start))));
            return end;
        }

        const std::size_t pos = after_bs + matched.size();
        const std::string_view m = matched;

        // --- Style / weight / colour-name / line-break instructions (no arg) --
        if (m == "b" || m == "i" || m == "ul" || m == "strike" || m == "plain" || m == "n" ||
            m == "date" || m == "time" || m == "black" || m == "blue" || m == "green" ||
            m == "cyan" || m == "red" || m == "magenta" || m == "yellow" || m == "white" ||
            m == "gray") {
            std::size_t end = (m == "n")
                                  ? ((pos < n && src_[pos] == ' ') ? pos + 1 : pos)
                                  : consume_terminator(pos, start);
            MathTextToken t;
            if (m == "b") t.kind = MathTextKind::Bold;
            else if (m == "i") t.kind = MathTextKind::Italic;
            else if (m == "ul") t.kind = MathTextKind::Underline;
            else if (m == "strike") t.kind = MathTextKind::Strike;
            else if (m == "plain") t.kind = MathTextKind::Plain;
            else if (m == "n") t.kind = MathTextKind::NewLine;
            else if (m == "date") t.kind = MathTextKind::Date;
            else if (m == "time") t.kind = MathTextKind::Time;
            else {
                t.kind = MathTextKind::ColorName;
                t.text = std::string(m);
                t.color = math_text_named_color(m);
                t.has_color = true;
            }
            t.raw = std::string(src_.substr(start, end - start));
            doc_.tokens.push_back(std::move(t));
            return end;
        }

        // --- Numeric argument instructions ------------------------------------
        if (m == "fs") return parse_numeric(start, pos, m, MathTextKind::FontScale, 1, 100000);
        if (m == "up") return parse_numeric(start, pos, m, MathTextKind::BaselineUp, 0, 100000);
        if (m == "dn") return parse_numeric(start, pos, m, MathTextKind::BaselineDown, 0, 100000);
        if (m == "sp") return parse_numeric(start, pos, m, MathTextKind::SavePosition, 1,
                                            static_cast<int>(kMathTextMaxPositions));
        if (m == "rp") return parse_numeric(start, pos, m, MathTextKind::RestorePosition, 1,
                                            static_cast<int>(kMathTextMaxPositions));
        if (m == "a") return parse_numeric(start, pos, m, MathTextKind::AnsiChar, 0, 255);

        if (m == "rgbr" || m == "rgbg" || m == "rgbb" || m == "rgba") {
            int value = -1;
            std::size_t p = pos;
            if (!read_uint(p, 255, value)) {
                const std::size_t end = skip_to_terminator(p);
                doc_.tokens.push_back(make_error(
                    start, end, "invalid numeric argument for \\" + std::string(m) + " instruction"));
                return end;
            }
            p = consume_terminator(p, start);
            MathTextToken t;
            t.kind = MathTextKind::ColorChannel;
            t.text = std::string(m);
            t.value = value;
            t.raw = std::string(src_.substr(start, p - start));
            doc_.tokens.push_back(std::move(t));
            return p;
        }

        if (m == "f") return parse_font_face(start, pos);
        if (m == "color") return parse_color(start, pos);
        if (m == "dt") return parse_datetime(start, pos);

        // Unreachable: every entry in kInstructionNames is handled above.
        const std::size_t end = skip_to_terminator(pos);
        doc_.tokens.push_back(make_error(start, end, "unhandled math-text instruction"));
        return end;
    }

    std::string_view src_;
    MathTextDoc doc_;
};

}  // namespace

core::ColorRGBA math_text_named_color(std::string_view name) noexcept {
    // Standard VGA palette for the nine basic colour instructions (App. B).
    if (name == "black")   return core::ColorRGBA{0, 0, 0, 255};
    if (name == "blue")    return core::ColorRGBA{0, 0, 255, 255};
    if (name == "green")   return core::ColorRGBA{0, 128, 0, 255};
    if (name == "cyan")    return core::ColorRGBA{0, 255, 255, 255};
    if (name == "red")     return core::ColorRGBA{255, 0, 0, 255};
    if (name == "magenta") return core::ColorRGBA{255, 0, 255, 255};
    if (name == "yellow")  return core::ColorRGBA{255, 255, 0, 255};
    if (name == "white")   return core::ColorRGBA{255, 255, 255, 255};
    if (name == "gray")    return core::ColorRGBA{128, 128, 128, 255};
    return core::ColorRGBA{0, 0, 0, 255};
}

MathTextDoc parse_mathtext(std::string_view src) {
    Parser p(src);
    return p.run();
}

core::Result<MathTextDoc> parse_mathtext_strict(std::string_view src) {
    MathTextDoc doc = parse_mathtext(src);
    if (!doc.issues.empty()) {
        const MathTextIssue& first = doc.issues.front();
        return core::make_error(
            core::ErrorCode::ParseError, first.message,
            "offset " + std::to_string(first.offset) + ": " +
                std::string(src.substr(first.offset, 16)));
    }
    return doc;
}

// --- State machine -------------------------------------------------------------

MathTextStateMachine::MathTextStateMachine() = default;

MathTextStateMachine::MathTextStateMachine(const MathTextStyle& base) {
    state_.style = base;
}

void MathTextStateMachine::apply(const MathTextDoc& doc) {
    for (const MathTextToken& t : doc.tokens) apply(t);
}

void MathTextStateMachine::reset_line_position() noexcept {
    state_.baseline_shift = 0.0;
    state_.saved_baseline.fill(0.0);
    state_.saved_valid.fill(false);
}

void MathTextStateMachine::apply(const MathTextToken& token) {
    MathTextStyle& st = state_.style;
    switch (token.kind) {
        case MathTextKind::Bold:
            st.bold = true;
            break;
        case MathTextKind::Italic:
            st.italic = true;
            break;
        case MathTextKind::Underline:
            st.underline = true;
            break;
        case MathTextKind::Strike:
            st.strike = true;
            break;
        case MathTextKind::Plain:
            st.bold = st.italic = st.underline = st.strike = false;
            break;
        case MathTextKind::FontFace:
            st.font_family = token.text;
            break;
        case MathTextKind::FontScale:
            if (token.value > 0) st.size_scale *= static_cast<double>(token.value) / 100.0;
            break;
        case MathTextKind::ColorName:
        case MathTextKind::ColorRGBA:
            if (token.has_color) st.color = token.color;
            break;
        case MathTextKind::ColorChannel: {
            const int v = static_cast<int>(token.value) & 0xFF;
            if (token.text == "rgbr") st.color.r = static_cast<uint8_t>(v);
            else if (token.text == "rgbg") st.color.g = static_cast<uint8_t>(v);
            else if (token.text == "rgbb") st.color.b = static_cast<uint8_t>(v);
            else if (token.text == "rgba") st.color.a = static_cast<uint8_t>(v);
            break;
        }
        case MathTextKind::BaselineUp:
            state_.baseline_shift += (static_cast<double>(token.value) / 100.0) * st.size_scale;
            break;
        case MathTextKind::BaselineDown:
            state_.baseline_shift -= (static_cast<double>(token.value) / 100.0) * st.size_scale;
            break;
        case MathTextKind::SavePosition: {
            const int idx = token.value - 1;
            if (idx >= 0 && idx < static_cast<int>(kMathTextMaxPositions)) {
                state_.saved_baseline[static_cast<std::size_t>(idx)] = state_.baseline_shift;
                state_.saved_valid[static_cast<std::size_t>(idx)] = true;
            }
            break;
        }
        case MathTextKind::RestorePosition: {
            const int idx = token.value - 1;
            if (idx >= 0 && idx < static_cast<int>(kMathTextMaxPositions)) {
                state_.baseline_shift = state_.saved_valid[static_cast<std::size_t>(idx)]
                                            ? state_.saved_baseline[static_cast<std::size_t>(idx)]
                                            : 0.0;
            }
            break;
        }
        case MathTextKind::ScopeOpen:
            scopes_.push_back(st);
            break;
        case MathTextKind::ScopeClose:
            if (!scopes_.empty()) {
                st = scopes_.back();
                scopes_.pop_back();
            }
            break;
        case MathTextKind::Text:
        case MathTextKind::NewLine:
        case MathTextKind::AnsiChar:
        case MathTextKind::Date:
        case MathTextKind::Time:
        case MathTextKind::DateTime:
        case MathTextKind::Error:
        default:
            break;
    }
}

}  // namespace gs::mathtext
