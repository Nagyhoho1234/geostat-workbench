// =============================================================================
//  gs_mathtext/serializer.cpp — Appendix B Math-Text serializer (Task T-012).
// =============================================================================

#include "serializer.hpp"

#include <string>
#include <string_view>

namespace gs::mathtext {
namespace {

void append_escaped_text(std::string& out, std::string_view text) {
    for (const char c : text) {
        if (c == '\\' || c == '{' || c == '}') out += '\\';
        out += c;
    }
}

[[nodiscard]] std::string color_rgba_spelling(const core::ColorRGBA& c) {
    return "(" + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b) +
           "," + std::to_string(c.a) + ")";
}

}  // namespace

std::string serialize_token_canonical(const MathTextToken& token) {
    switch (token.kind) {
        case MathTextKind::Text: {
            std::string out;
            append_escaped_text(out, token.text);
            return out;
        }
        case MathTextKind::NewLine:    return "\\n ";
        case MathTextKind::Bold:       return "\\b ";
        case MathTextKind::Italic:     return "\\i ";
        case MathTextKind::Underline:  return "\\ul ";
        case MathTextKind::Strike:     return "\\strike ";
        case MathTextKind::Plain:      return "\\plain ";
        case MathTextKind::FontFace:
            return "\\f\"" + token.text + "\" ";
        case MathTextKind::FontScale:
            return "\\fs" + std::to_string(token.value) + " ";
        case MathTextKind::ColorName: {
            const std::string name = token.text.empty() ? std::string("black") : token.text;
            return "\\" + name + " ";
        }
        case MathTextKind::ColorChannel:
            return "\\" + token.text + std::to_string(token.value) + " ";
        case MathTextKind::ColorRGBA:
            return "\\color " + color_rgba_spelling(token.color) + " ";
        case MathTextKind::BaselineUp:
            return "\\up" + std::to_string(token.value) + " ";
        case MathTextKind::BaselineDown:
            return "\\dn" + std::to_string(token.value) + " ";
        case MathTextKind::SavePosition:
            return "\\sp" + std::to_string(token.value) + " ";
        case MathTextKind::RestorePosition:
            return "\\rp" + std::to_string(token.value) + " ";
        case MathTextKind::AnsiChar:
            return "\\a" + std::to_string(token.value) + " ";
        case MathTextKind::Date:       return "\\date ";
        case MathTextKind::Time:       return "\\time ";
        case MathTextKind::DateTime:
            return "\\dt(\"" + token.text + "\") ";
        case MathTextKind::ScopeOpen:  return "{";
        case MathTextKind::ScopeClose: return "}";
        case MathTextKind::Error:
        default:
            return token.raw;
    }
}

std::string serialize_mathtext_canonical(const MathTextDoc& doc) {
    std::string out;
    for (const MathTextToken& t : doc.tokens) out += serialize_token_canonical(t);
    return out;
}

std::string serialize_mathtext(const MathTextDoc& doc) {
    std::string out;
    for (const MathTextToken& t : doc.tokens) {
        if (t.kind == MathTextKind::Text) {
            // Text tokens carry resolved literal characters; escapes are rebuilt.
            append_escaped_text(out, t.text);
        } else if (!t.raw.empty()) {
            out += t.raw;
        } else {
            out += serialize_token_canonical(t);
        }
    }
    return out;
}

}  // namespace gs::mathtext
