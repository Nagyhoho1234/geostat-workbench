// =============================================================================
//  tests/unit/test_t-009.cpp — Appendix A expression lexer/parser (T-009)
//
//  Covers:
//    * Every Appendix A syntax example (fn calls, ranges, ternary, IF, strings)
//    * All 14 precedence tiers, associativity, and parenthesised overrides
//    * Reserved keywords AND/OR/XOR/NOT/IF rejected as variable names
//    * Literal lexing (integers, floats, exponents, strings, ranges)
//    * Malformed input error reporting (ErrorCode::ParseError)
// =============================================================================

#include "../../libs/gs_expr/src/parser.hpp"
#include "../../libs/gs_expr/src/lexer.hpp"
#include "../../libs/gs_expr/src/ast.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

using namespace gs::expr;
using gs::core::ErrorCode;

namespace {

// Parse and dump as S-expression; fails the test if parsing fails.
std::string ast_of(std::string_view src) {
    auto parsed = parse(src);
    if (!parsed) {
        FAIL("failed to parse: " << src << " -> " << parsed.error().message << " ("
                                 << parsed.error().detail << ")");
    }
    return dump_ast(**parsed);
}

void require_error(std::string_view src) {
    auto parsed = parse(src);
    REQUIRE_FALSE(parsed.has_value());
    REQUIRE(parsed.error().code == ErrorCode::ParseError);
}

} // namespace

// --- Appendix A examples ------------------------------------------------------

TEST_CASE("T-009 Appendix A math examples parse", "[t009][expr]") {
    REQUIRE(ast_of("x^2") == "(^ X 2)");
    REQUIRE(ast_of("pow(x,2)") == "(pow X 2)");
    REQUIRE(ast_of("ln(x)") == "(ln X)");
    REQUIRE(ast_of("log10(x)") == "(log10 X)");
    REQUIRE(ast_of("(1-exp(-X))") == "(- 1 (exp (- X)))");
    REQUIRE(ast_of("(1-exp(-X*X))") == "(- 1 (exp (* (- X) X)))");
    REQUIRE(ast_of("1-(sin(x)/x)") == "(- 1 (/ (sin X) X))");
    REQUIRE(ast_of("x^2/(1+x^2)") == "(/ (^ X 2) (+ 1 (^ X 2)))");
    REQUIRE(ast_of("(2 * X) - X^2") == "(- (* 2 X) (^ X 2))");
    REQUIRE(ast_of("( x^2+ y^2)*(sin(8*atan(x*y)))") ==
            "(* (+ (^ X 2) (^ Y 2)) (sin (* 8 (atan (* X Y)))))");
}

TEST_CASE("T-009 Appendix A function syntax parses", "[t009][expr]") {
    // Trig / Bessel / exp / misc
    REQUIRE(ast_of("sin(d2r (30))") == "(sin (d2r 30))");
    REQUIRE(ast_of("atan2(y,x)") == "(atan2 Y X)");
    REQUIRE(ast_of("jn(2,x)") == "(jn 2 X)");
    REQUIRE(ast_of("yn(1,x)") == "(yn 1 X)");
    REQUIRE(ast_of("fmod(x,y)") == "(fmod X Y)");
    REQUIRE(ast_of("round(pi(),3)") == "(round (pi) 3)");
    REQUIRE(ast_of("sign(x)") == "(sign X)");
    REQUIRE(ast_of("r2d(atan(1))") == "(r2d (atan 1))");

    // Interval stats with ranges (case-insensitive variables, reverse ranges)
    REQUIRE(ast_of("sum(a..z)") == "(sum (.. A Z))");
    REQUIRE(ast_of("SUM(Z..A)") == "(sum (.. Z A))");
    REQUIRE(ast_of("sum(A..z)") == "(sum (.. A Z))");
    REQUIRE(ast_of("avg(_1.._5)") == "(avg (.. _1 _5))");
    REQUIRE(ast_of("sum(_1.._5)") == "(sum (.. _1 _5))");
    REQUIRE(ast_of("std(_1.._5)") == "(std (.. _1 _5))");
    REQUIRE(ast_of("rowmin (a..z)") == "(rowmin (.. A Z))");
    REQUIRE(ast_of("rowmax(_1.._5)") == "(rowmax (.. _1 _5))");
    REQUIRE(ast_of("avg(A1..A6)") == "(avg (.. A1 A6))");

    // String comparison functions
    REQUIRE(ast_of("strcmp(x,y)") == "(strcmp X Y)");
    REQUIRE(ast_of("stricmp(x,y)") == "(stricmp X Y)");
    REQUIRE(ast_of("strncmp(x,y,z)") == "(strncmp X Y Z)");
    REQUIRE(ast_of("strnicmp(x,y,z)") == "(strnicmp X Y Z)");
    REQUIRE(ast_of("ftoa(x,2)") == "(ftoa X 2)");
    REQUIRE(ast_of("strlen(x)") == "(strlen X)");

    // Boolean / IF / ternary
    REQUIRE(ast_of("IF(p1,p2,p3)") == "(IF P1 P2 P3)");
    REQUIRE(ast_of("if (p1,p2,p3)") == "(IF P1 P2 P3)");
    REQUIRE(ast_of("p1?p2:p3") == "(?: P1 P2 P3)");
    REQUIRE(ast_of("IF(X>0, 1, IF(X=0, 0, -1))") ==
            "(IF (> X 0) 1 (IF (= X 0) 0 (- 1)))");

    // Case-insensitive identifiers: variables uppercase, functions lowercase
    REQUIRE(ast_of("Sin(X) + cOs(y)") == "(+ (sin X) (cos Y))");
}

TEST_CASE("T-009 literals: numbers, strings, integer flags", "[t009][expr]") {
    auto n = parse("42");
    REQUIRE(n.has_value());
    REQUIRE((*n)->is<NumberLit>());
    REQUIRE((*n)->as<NumberLit>().is_integer);
    REQUIRE((*n)->as<NumberLit>().integer == 42);
    REQUIRE((*n)->as<NumberLit>().value == 42.0);

    auto f = parse("3.5e2");
    REQUIRE(f.has_value());
    REQUIRE_FALSE((*f)->as<NumberLit>().is_integer);
    REQUIRE((*f)->as<NumberLit>().value == 350.0);

    auto d = parse(".25");
    REQUIRE(d.has_value());
    REQUIRE((*d)->as<NumberLit>().value == 0.25);

    auto s = parse("\"hello \\\"quoted\\\"\"");
    REQUIRE(s.has_value());
    REQUIRE((*s)->is<StringLit>());
    REQUIRE((*s)->as<StringLit>().value == "hello \"quoted\"");
    REQUIRE(dump_ast(**s) == "\"hello \\\"quoted\\\"\"");
    // Escape decoding in strings.
    auto esc = parse("\"a\\tb\\nc\\\\d\"");
    REQUIRE(esc.has_value());
    REQUIRE((*esc)->as<StringLit>().value == "a\tb\nc\\d");

    auto v = parse("a1");
    REQUIRE(v.has_value());
    REQUIRE((*v)->is<VariableRef>());
    REQUIRE((*v)->as<VariableRef>().name == "A1");
}

// --- 14 precedence tiers ------------------------------------------------------

TEST_CASE("T-009 tier 1: prefix ! NOT ~ + -", "[t009][expr][precedence]") {
    REQUIRE(ast_of("!x") == "(! X)");
    REQUIRE(ast_of("NOT x") == "(! X)");
    REQUIRE(ast_of("~x") == "(~ X)");
    REQUIRE(ast_of("-x") == "(- X)");
    REQUIRE(ast_of("+x") == "(+ X)");
    REQUIRE(ast_of("!!x") == "(! (! X))");
    REQUIRE(ast_of("--x") == "(- (- X))");
    // Unary sits below ^: -x^2 == -(x^2), NOT x^2 == NOT(x^2)
    REQUIRE(ast_of("-x^2") == "(- (^ X 2))");
    REQUIRE(ast_of("!x^2") == "(! (^ X 2))");
    REQUIRE(ast_of("-(x+1)") == "(- (+ X 1))");
}

TEST_CASE("T-009 tier 2: ^ is right associative", "[t009][expr][precedence]") {
    REQUIRE(ast_of("2^3") == "(^ 2 3)");
    REQUIRE(ast_of("2^3^2") == "(^ 2 (^ 3 2))");
    REQUIRE(ast_of("(2^3)^2") == "(^ (^ 2 3) 2)");
    // Unary allowed on exponent: 2^-3 == 2^(-3)
    REQUIRE(ast_of("2^-3") == "(^ 2 (- 3))");
    REQUIRE(ast_of("2^-x^2") == "(^ 2 (- (^ X 2)))");
}

TEST_CASE("T-009 tier 3 and 4: * / % above + -", "[t009][expr][precedence]") {
    REQUIRE(ast_of("a + b * c") == "(+ A (* B C))");
    REQUIRE(ast_of("a * b + c") == "(+ (* A B) C)");
    REQUIRE(ast_of("a - b / c") == "(- A (/ B C))");
    REQUIRE(ast_of("a % b * c") == "(* (% A B) C)");
    // Left associative within a tier
    REQUIRE(ast_of("8/4/2") == "(/ (/ 8 4) 2)");
    REQUIRE(ast_of("1 - 2 + 3") == "(+ (- 1 2) 3)");
    REQUIRE(ast_of("1 - 2 - 3") == "(- (- 1 2) 3)");
}

TEST_CASE("T-009 tier 5 and 6: shifts above relational", "[t009][expr][precedence]") {
    REQUIRE(ast_of("1 + 2 << 3") == "(<< (+ 1 2) 3)");
    REQUIRE(ast_of("a >> b << c") == "(<< (>> A B) C)");
    REQUIRE(ast_of("a << 1 < b + 2") == "(< (<< A 1) (+ B 2))");
    REQUIRE(ast_of("a <= b >= c > d < e") == "(< (> (>= (<= A B) C) D) E)");
}

TEST_CASE("T-009 tier 7: equality below relational", "[t009][expr][precedence]") {
    REQUIRE(ast_of("a < b = c") == "(= (< A B) C)");
    REQUIRE(ast_of("a = b + 1") == "(= A (+ B 1))");
    REQUIRE(ast_of("a != b") == "(<> A B)");
    REQUIRE(ast_of("a <> b") == "(<> A B)");
    REQUIRE(ast_of("a == b") == "(= A B)");
    REQUIRE(ast_of("a <= b == c >= d") == "(= (<= A B) (>= C D))");
    REQUIRE(ast_of("a = b = c") == "(= (= A B) C)");
}

TEST_CASE("T-009 tier 8 to 10: & then XOR then |", "[t009][expr][precedence]") {
    REQUIRE(ast_of("a = 1 & b = 2") == "(& (= A 1) (= B 2))");
    REQUIRE(ast_of("a & b & c") == "(& (& A B) C)");
    REQUIRE(ast_of("a & b XOR c & d") == "(XOR (& A B) (& C D))");
    REQUIRE(ast_of("a xor b") == "(XOR A B)");
    REQUIRE(ast_of("a XOR b | c XOR d") == "(| (XOR A B) (XOR C D))");
    REQUIRE(ast_of("a | b | c") == "(| (| A B) C)");
    REQUIRE(ast_of("a | b & c") == "(| A (& B C))");
}

TEST_CASE("T-009 tier 11 and 12: &&/AND above ||/OR", "[t009][expr][precedence]") {
    REQUIRE(ast_of("a | b && c") == "(AND (| A B) C)");
    REQUIRE(ast_of("a && b && c") == "(AND (AND A B) C)");
    REQUIRE(ast_of("a AND b") == "(AND A B)");
    REQUIRE(ast_of("a and b or c") == "(OR (AND A B) C)");
    REQUIRE(ast_of("a && b || c") == "(OR (AND A B) C)");
    REQUIRE(ast_of("a OR b OR c") == "(OR (OR A B) C)");
    REQUIRE(ast_of("a || b && c") == "(OR A (AND B C))");
    REQUIRE(ast_of("a XOR b && c") == "(AND (XOR A B) C)");
}

TEST_CASE("T-009 tier 13: ternary ?: is right associative and loosest", "[t009][expr][precedence]") {
    REQUIRE(ast_of("a?b:c") == "(?: A B C)");
    REQUIRE(ast_of("a ? b : c ? d : e") == "(?: A B (?: C D E))");
    REQUIRE(ast_of("a || b ? c : d") == "(?: (OR A B) C D)");
    REQUIRE(ast_of("a ? b || c : d + e") == "(?: A (OR B C) (+ D E))");
    REQUIRE(ast_of("x > 0 ? x : -x") == "(?: (> X 0) X (- X))");
}

TEST_CASE("T-009 tier 14: IF(...) and mixed tiers", "[t009][expr][precedence]") {
    REQUIRE(ast_of("IF(a > 0, 1, 0)") == "(IF (> A 0) 1 0)");
    REQUIRE(ast_of("1 + IF(a, b, c)") == "(+ 1 (IF A B C))");
    REQUIRE(ast_of("IF(a, b ? c : d, e)") == "(IF A (?: B C D) E)");
    // Full chain: || is loosest binary, ^ tightest binary
    REQUIRE(ast_of("a || b && c XOR d & e = f < g << h + i * j ^ k") ==
            "(OR A (AND B (XOR C (& D (= E (< F (<< G (+ H (* I (^ J K))))))))))");
}

// --- Reserved keywords --------------------------------------------------------

TEST_CASE("T-009 reserved keywords AND/OR/XOR/NOT/IF cannot be variable names",
          "[t009][expr][reserved]") {
    for (std::string_view kw : {"AND", "OR", "XOR", "NOT", "IF"}) {
        REQUIRE(is_reserved_keyword(kw));
    }
    REQUIRE(is_reserved_keyword("and"));
    REQUIRE(is_reserved_keyword("Or"));
    REQUIRE(is_reserved_keyword("xOr"));
    REQUIRE(is_reserved_keyword("not"));
    REQUIRE(is_reserved_keyword("if"));
    REQUIRE_FALSE(is_reserved_keyword("ANDY"));
    REQUIRE_FALSE(is_reserved_keyword("ORBIT"));
    REQUIRE_FALSE(is_reserved_keyword("IFX"));
    REQUIRE_FALSE(is_reserved_keyword("NOT1"));
    REQUIRE_FALSE(is_reserved_keyword("X"));

    // Bare keyword in variable position is a parse error.
    require_error("AND");
    require_error("OR");
    require_error("XOR");
    require_error("NOT");
    require_error("IF");
    require_error("x + AND");
    require_error("x + OR");
    require_error("x + XOR");
    require_error("x + NOT");
    require_error("x + IF");
    require_error("IF + 1");
    require_error("(AND)");
    require_error("sum(AND)");
    require_error("a & AND");

    // Keywords as function names are rejected too (IF( is the IF form).
    require_error("AND(x)");
    require_error("XOR(1,2)");
    // NOT(x) is legal prefix NOT applied to a parenthesised operand.
    REQUIRE(ast_of("NOT(x)") == "(! X)");
    require_error("NOT(y,x)");
    require_error("IF(1,2)");
    require_error("IF(1,2,3,4)");
}

// --- Lexical / syntactic errors ----------------------------------------------

TEST_CASE("T-009 malformed input yields ParseError", "[t009][expr][errors]") {
    require_error("");
    require_error("   ");
    require_error("1 +");
    require_error("(1 + 2");
    require_error("1 + 2)");
    require_error("1 2");
    require_error("sin(");
    require_error("sin(1,)");
    require_error("a ? b");
    require_error("a ? b :");
    require_error("@");
    require_error("1 # 2");
    require_error("\"unterminated");
    require_error("1e");
    require_error("1e+");
    require_error("..");
    require_error("1..2");
    require_error("a..2");
    require_error("sum(a..)");
    require_error(std::string(257, 'a'));  // identifier > 256 chars

    // Exactly 256 chars is accepted.
    auto ok = parse(std::string(256, 'x'));
    REQUIRE(ok.has_value());
}

TEST_CASE("T-009 lexer token stream and token names", "[t009][expr][lexer]") {
    auto toks = lex("a AND b <> 1.5");
    REQUIRE(toks.has_value());
    REQUIRE(toks->size() == 6);
    REQUIRE((*toks)[0].kind == TokenKind::Identifier);
    REQUIRE((*toks)[1].kind == TokenKind::And);
    REQUIRE((*toks)[2].kind == TokenKind::Identifier);
    REQUIRE((*toks)[3].kind == TokenKind::NotEqual);
    REQUIRE((*toks)[4].kind == TokenKind::Number);
    REQUIRE((*toks)[4].number == 1.5);
    REQUIRE((*toks)[5].kind == TokenKind::End);

    REQUIRE(token_kind_name(TokenKind::And) == "AND");
    REQUIRE(token_kind_name(TokenKind::PipePipe) == "'||'");
    REQUIRE(token_kind_name(TokenKind::Range) == "'..'");

    // Spans point back into the source.
    REQUIRE((*toks)[1].span.offset == 2);
    REQUIRE((*toks)[1].span.length == 3);

    // Range lexing vs decimals.
    auto range_toks = lex("1.5..2.5");
    REQUIRE(range_toks.has_value());
    REQUIRE((*range_toks)[0].kind == TokenKind::Number);
    REQUIRE((*range_toks)[0].number == 1.5);
    REQUIRE((*range_toks)[1].kind == TokenKind::Range);
    REQUIRE((*range_toks)[2].kind == TokenKind::Number);
    REQUIRE((*range_toks)[2].number == 2.5);
}

TEST_CASE("T-009 IF(...) participates as primary expression in compound expressions",
          "[t009][expr][precedence][f02]") {
    REQUIRE(ast_of("IF(x > 0, 1, 0) + 10") == "(+ (IF (> X 0) 1 0) 10)");
    REQUIRE(ast_of("IF(a, b, c) * 2") == "(* (IF A B C) 2)");
    REQUIRE(ast_of("IF(a, 1, 0) == 1") == "(= (IF A 1 0) 1)");
    REQUIRE(ast_of("1 + IF(a, 2, 3)") == "(+ 1 (IF A 2 3))");
    REQUIRE(ast_of("IF(a, 1, 0) + IF(b, 2, 0)") == "(+ (IF A 1 0) (IF B 2 0))");
    REQUIRE(ast_of("-IF(a, 1, 2)") == "(- (IF A 1 2))");
    REQUIRE(ast_of("IF(a, 2, 3)^2") == "(^ (IF A 2 3) 2)");
    REQUIRE(ast_of("IF(a, 1, 0) ? 10 : 20") == "(?: (IF A 1 0) 10 20)");
    REQUIRE(ast_of("IF(a, IF(b, 1, 2) + 3, 4) * 5") ==
            "(* (IF A (+ (IF B 1 2) 3) 4) 5)");
    require_error("IF == 1");
}
