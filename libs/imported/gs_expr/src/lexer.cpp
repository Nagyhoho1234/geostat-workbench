#include "lexer.hpp"
#include "expr_safe_cast.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <vector>
#include "gs/core/charconv.hpp"

namespace gs::expr {

namespace {

using core::Error;
using core::ErrorCode;
using core::make_error;
using core::Result;
using core::unexpected;

[[nodiscard]] bool is_ascii_digit(char c) noexcept { return c >= '0' && c <= '9'; }
[[nodiscard]] bool is_ascii_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
[[nodiscard]] bool is_ident_start(char c) noexcept { return is_ascii_alpha(c) || c == '_'; }
[[nodiscard]] bool is_ident_continue(char c) noexcept {
    return is_ascii_alpha(c) || is_ascii_digit(c) || c == '_';
}
[[nodiscard]] bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

[[nodiscard]] std::string offset_detail(std::size_t offset) {
    return "at offset " + std::to_string(offset);
}

[[nodiscard]] Result<void> lex_error(std::string message, std::size_t offset) {
    return unexpected(make_error(ErrorCode::ParseError, std::move(message), offset_detail(offset)));
}

class Lexer {
public:
    explicit Lexer(std::string_view src) : src_(src) {}

    [[nodiscard]] Result<std::vector<Token>> run() {
        std::vector<Token> tokens;
        tokens.reserve(src_.size() / 2 + 4);
        while (true) {
            skip_whitespace();
            if (pos_ >= src_.size()) {
                tokens.push_back(Token{TokenKind::End, SourceSpan{static_cast<std::uint32_t>(pos_), 0}, {}, 0.0, 0, false});
                break;
            }
            const std::size_t start = pos_;
            const char c = src_[pos_];
            if (is_ascii_digit(c) || (c == '.' && pos_ + 1 < src_.size() && is_ascii_digit(src_[pos_ + 1]))) {
                auto tok = lex_number();
                if (!tok) return unexpected(tok.error());
                tokens.push_back(std::move(*tok));
            } else if (is_ident_start(c)) {
                tokens.push_back(lex_identifier_or_keyword());
            } else if (c == '"') {
                auto tok = lex_string();
                if (!tok) return unexpected(tok.error());
                tokens.push_back(std::move(*tok));
            } else {
                auto tok = lex_operator_or_punct(start);
                if (!tok) return unexpected(tok.error());
                tokens.push_back(std::move(*tok));
            }
        }
        return tokens;
    }

private:
    void skip_whitespace() noexcept {
        while (pos_ < src_.size() && is_space(src_[pos_])) ++pos_;
    }

    [[nodiscard]] SourceSpan span_from(std::size_t start) const noexcept {
        return SourceSpan{static_cast<std::uint32_t>(start),
                          static_cast<std::uint32_t>(pos_ - start)};
    }

    [[nodiscard]] Token make_token(TokenKind kind, std::size_t start) const {
        Token t;
        t.kind = kind;
        t.span = span_from(start);
        t.lexeme = std::string(src_.substr(start, pos_ - start));
        return t;
    }

    [[nodiscard]] Result<Token> lex_number() {
        const std::size_t start = pos_;
        bool has_dot = false;
        bool has_exp = false;

        while (pos_ < src_.size() && is_ascii_digit(src_[pos_])) ++pos_;

        // A '.' is a decimal point only when followed by a digit; '..' is the range operator.
        if (pos_ < src_.size() && src_[pos_] == '.' && pos_ + 1 < src_.size() &&
            is_ascii_digit(src_[pos_ + 1])) {
            has_dot = true;
            ++pos_;
            while (pos_ < src_.size() && is_ascii_digit(src_[pos_])) ++pos_;
        }

        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            const std::size_t exp_pos = pos_;
            std::size_t probe = pos_ + 1;
            if (probe < src_.size() && (src_[probe] == '+' || src_[probe] == '-')) ++probe;
            if (probe < src_.size() && is_ascii_digit(src_[probe])) {
                has_exp = true;
                pos_ = probe;
                while (pos_ < src_.size() && is_ascii_digit(src_[pos_])) ++pos_;
            } else {
                auto err = lex_error("malformed exponent in number literal", exp_pos);
                return unexpected(err.error());
            }
        }

        const std::string text(src_.substr(start, pos_ - start));
        Token tok = make_token(TokenKind::Number, start);

        bool ok_parse = false;
        if (!has_dot && !has_exp) {
            // Parse as a 64-bit integer first; fall back to double on overflow.
            // std::from_chars is locale-independent (unlike strtoll/strtod).
            long long v = 0;
            const auto res = gs::core::from_chars(text.data(), text.data() + text.size(), v, 10);
            if (res.ec == std::errc{} && res.ptr == text.data() + text.size()) {
                tok.integer = static_cast<std::int64_t>(v);
                tok.number = static_cast<double>(v);
                tok.is_integer = true;
                ok_parse = true;
            }
        }
        if (!ok_parse) {
            // Locale-independent: strtod would reject "1.5" under a comma-decimal
            // LC_NUMERIC (de_DE, hu_HU, ...). Out-of-range (overflow and
            // underflow) is reported as result_out_of_range, like ERANGE before.
            double v = 0.0;
            const auto res = gs::core::from_chars(text.data(), text.data() + text.size(), v,
                                             std::chars_format::general);
            if (res.ec != std::errc{} || res.ptr != text.data() + text.size() || !std::isfinite(v)) {
                auto err = lex_error("invalid number literal '" + text + "'", start);
                return unexpected(err.error());
            }
            tok.number = v;
            tok.integer = detail::safe_to_i64(v);
            tok.is_integer = false;
        }
        return tok;
    }

    [[nodiscard]] Token lex_identifier_or_keyword() {
        const std::size_t start = pos_;
        while (pos_ < src_.size() && is_ident_continue(src_[pos_])) ++pos_;
        Token tok = make_token(TokenKind::Identifier, start);

        const std::string folded = canonical_identifier(tok.lexeme);
        if (folded == "AND") {
            tok.kind = TokenKind::And;
        } else if (folded == "OR") {
            tok.kind = TokenKind::Or;
        } else if (folded == "XOR") {
            tok.kind = TokenKind::Xor;
        } else if (folded == "NOT") {
            tok.kind = TokenKind::Not;
        } else if (folded == "IF") {
            tok.kind = TokenKind::If;
        }
        return tok;
    }

    [[nodiscard]] Result<Token> lex_string() {
        const std::size_t start = pos_;
        ++pos_;  // consume opening quote
        std::string value;
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == '"') {
                ++pos_;
                Token tok = make_token(TokenKind::String, start);
                tok.lexeme = value;  // decoded contents live in lexeme for strings
                return tok;
            }
            if (c == '\\' && pos_ + 1 < src_.size()) {
                ++pos_;
                const char esc = src_[pos_++];
                switch (esc) {
                    case 'n': value.push_back('\n'); break;
                    case 't': value.push_back('\t'); break;
                    case 'r': value.push_back('\r'); break;
                    case '\\': value.push_back('\\'); break;
                    case '"': value.push_back('"'); break;
                    default: value.push_back(esc); break;
                }
                continue;
            }
            if (c == '\n' || c == '\r') {
                auto err = lex_error("unterminated string literal", start);
                return unexpected(err.error());
            }
            value.push_back(c);
            ++pos_;
        }
        auto err = lex_error("unterminated string literal", start);
        return unexpected(err.error());
    }

    [[nodiscard]] Result<Token> lex_operator_or_punct(std::size_t start) {
        const char c = src_[pos_];
        auto single = [&](TokenKind kind) -> Result<Token> {
            ++pos_;
            return make_token(kind, start);
        };
        auto peek = [&](std::size_t ahead) -> char {
            return (pos_ + ahead < src_.size()) ? src_[pos_ + ahead] : '\0';
        };

        switch (c) {
            case '(': return single(TokenKind::LParen);
            case ')': return single(TokenKind::RParen);
            case ',': return single(TokenKind::Comma);
            case '?': return single(TokenKind::Question);
            case ':': return single(TokenKind::Colon);
            case '+': return single(TokenKind::Plus);
            case '-': return single(TokenKind::Minus);
            case '*': return single(TokenKind::Star);
            case '/': return single(TokenKind::Slash);
            case '%': return single(TokenKind::Percent);
            case '^': return single(TokenKind::Caret);
            case '~': return single(TokenKind::Tilde);

            case '.':
                if (peek(1) == '.') {
                    pos_ += 2;
                    return make_token(TokenKind::Range, start);
                }
                break;

            case '!':
                if (peek(1) == '=') {
                    pos_ += 2;
                    return make_token(TokenKind::NotEqual, start);
                }
                return single(TokenKind::Bang);

            case '=':
                if (peek(1) == '=') {
                    pos_ += 2;
                    return make_token(TokenKind::EqualEqual, start);
                }
                return single(TokenKind::Equal);

            case '<':
                if (peek(1) == '<') {
                    pos_ += 2;
                    return make_token(TokenKind::ShiftLeft, start);
                }
                if (peek(1) == '=') {
                    pos_ += 2;
                    return make_token(TokenKind::LessEqual, start);
                }
                if (peek(1) == '>') {
                    pos_ += 2;
                    return make_token(TokenKind::NotEqual, start);
                }
                return single(TokenKind::Less);

            case '>':
                if (peek(1) == '>') {
                    pos_ += 2;
                    return make_token(TokenKind::ShiftRight, start);
                }
                if (peek(1) == '=') {
                    pos_ += 2;
                    return make_token(TokenKind::GreaterEqual, start);
                }
                return single(TokenKind::Greater);

            case '&':
                if (peek(1) == '&') {
                    pos_ += 2;
                    return make_token(TokenKind::AmpAmp, start);
                }
                return single(TokenKind::Amp);

            case '|':
                if (peek(1) == '|') {
                    pos_ += 2;
                    return make_token(TokenKind::PipePipe, start);
                }
                return single(TokenKind::Pipe);

            default:
                break;
        }

        auto err = lex_error(std::string("unexpected character '") + c + "'", start);
        return unexpected(err.error());
    }

    std::string_view src_;
    std::size_t pos_{0};
};

}  // namespace

std::string_view token_kind_name(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::End:          return "end of input";
        case TokenKind::Number:       return "number";
        case TokenKind::String:       return "string";
        case TokenKind::Identifier:   return "identifier";
        case TokenKind::And:          return "AND";
        case TokenKind::Or:           return "OR";
        case TokenKind::Xor:          return "XOR";
        case TokenKind::Not:          return "NOT";
        case TokenKind::If:           return "IF";
        case TokenKind::LParen:       return "'('";
        case TokenKind::RParen:       return "')'";
        case TokenKind::Comma:        return "','";
        case TokenKind::Question:     return "'?'";
        case TokenKind::Colon:        return "':'";
        case TokenKind::Range:        return "'..'";
        case TokenKind::Plus:         return "'+'";
        case TokenKind::Minus:        return "'-'";
        case TokenKind::Star:         return "'*'";
        case TokenKind::Slash:        return "'/'";
        case TokenKind::Percent:      return "'%'";
        case TokenKind::Caret:        return "'^'";
        case TokenKind::Bang:         return "'!'";
        case TokenKind::Tilde:        return "'~'";
        case TokenKind::Amp:          return "'&'";
        case TokenKind::AmpAmp:       return "'&&'";
        case TokenKind::Pipe:         return "'|'";
        case TokenKind::PipePipe:     return "'||'";
        case TokenKind::ShiftLeft:    return "'<<'";
        case TokenKind::ShiftRight:   return "'>>'";
        case TokenKind::Less:         return "'<'";
        case TokenKind::LessEqual:    return "'<='";
        case TokenKind::Greater:      return "'>'";
        case TokenKind::GreaterEqual: return "'>='";
        case TokenKind::EqualEqual:   return "'=='";
        case TokenKind::NotEqual:     return "'!='";
        case TokenKind::Equal:        return "'='";
    }
    return "unknown token";
}

bool is_reserved_keyword(std::string_view identifier) noexcept {
    const std::string folded = canonical_identifier(identifier);
    return folded == "AND" || folded == "OR" || folded == "XOR" || folded == "NOT" ||
           folded == "IF";
}

Result<std::vector<Token>> lex(std::string_view src) {
    Lexer lexer(src);
    auto tokens = lexer.run();
    if (!tokens) return unexpected(tokens.error());
    // Enforce the 256-character limit on identifiers (App. A "Variable Names").
    for (const Token& tok : *tokens) {
        if (tok.kind == TokenKind::Identifier && tok.lexeme.size() > kMaxIdentifierLength) {
            return unexpected(make_error(ErrorCode::ParseError,
                                         "identifier exceeds 256 characters",
                                         offset_detail(tok.span.offset)));
        }
    }
    return tokens;
}

}  // namespace gs::expr
