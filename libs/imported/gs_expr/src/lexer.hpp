#pragma once
// =============================================================================
//  gs_expr/lexer.hpp — Tokenizer for the Appendix A math expression DSL
//  (Task T-009).
//
//  Lexical elements:
//    * integer and floating-point number literals (with exponent)
//    * double-quoted string literals
//    * identifiers: letters, digits, '_' (case-insensitive; max 256 chars)
//    * reserved keywords (case-insensitive, never valid as variables):
//          AND  OR  XOR  NOT  IF
//    * operators:  ! ~ ^ * / % + - << >> < > <= >= == != <> = & && | || ? :
//    * punctuation: ( ) , and the range operator '..'
// =============================================================================

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <gs/core/types.hpp>
#include <cstddef>

#include "ast.hpp"

namespace gs::expr {

enum class TokenKind : std::uint8_t {
    End,
    Number,
    String,
    Identifier,

    // Reserved keywords
    And,  // AND
    Or,   // OR
    Xor,  // XOR
    Not,  // NOT
    If,   // IF

    // Punctuation
    LParen,
    RParen,
    Comma,
    Question,
    Colon,
    Range,  // ..

    // Operators
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,
    Bang,
    Tilde,
    Amp,
    AmpAmp,
    Pipe,
    PipePipe,
    ShiftLeft,
    ShiftRight,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    EqualEqual,
    NotEqual,
    Equal
};

struct Token {
    TokenKind kind{TokenKind::End};
    SourceSpan span{};
    std::string lexeme;   // exact source text of the token
    double number{0.0};   // valid when kind == Number
    std::int64_t integer{0};  // valid when kind == Number && is_integer
    bool is_integer{false};
};

[[nodiscard]] std::string_view token_kind_name(TokenKind kind) noexcept;

// Largest identifier length accepted by the Appendix A spec.
inline constexpr std::size_t kMaxIdentifierLength = 256;

// True when the identifier text (any case) is one of the reserved keywords
// AND, OR, XOR, NOT, IF.
[[nodiscard]] bool is_reserved_keyword(std::string_view identifier) noexcept;

// Tokenizes `src`. The returned token stream always ends with TokenKind::End.
// Errors are reported as ErrorCode::ParseError with the offending byte offset
// in Error::detail.
[[nodiscard]] core::Result<std::vector<Token>> lex(std::string_view src);

}  // namespace gs::expr
