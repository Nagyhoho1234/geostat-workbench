#pragma once
// =============================================================================
//  gs_expr/ast.hpp — Expression DSL abstract syntax tree & operators
//  (Task T-009, Appendix A "Mathematical Functions").
//
//  Appendix A operator precedence (1 binds tightest, 14 loosest):
//     1. ! NOT ~           (prefix)
//     2. ^                 (right associative)
//     3. * / %
//     4. + -
//     5. << >>
//     6. < > <= >=
//     7. == != <> =        (= is listed as an equality comparison in App. A)
//     8. &
//     9. XOR
//    10. |
//    11. && AND
//    12. || OR
//    13. ?:                (right associative)
//    14. IF(cond, a, b)    (reserved keyword form)
//
//  Unary + / - bind together with tier 1, but looser than ^ so that -x^2 is
//  -(x^2) and 2^-3 is 2^(-3) (standard mathematical convention).
//
//  Variable names are case-insensitive; the AST stores canonical uppercase
//  names for variables (and canonical lowercase names for function callees).
// =============================================================================

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <tuple>

namespace gs::expr {

// Evaluation domain. Grid Math exposes X/Y/Z grid coordinates, Worksheet
// Transform exposes columns (A), rows (_1), cells (A1) and interval stats.
// The lexer/parser are domain-agnostic; domain checks belong to the compiler.
enum class ExprDomain : std::uint8_t {
    Grid,
    Worksheet
};

// Byte offset + length into the original source string.
struct SourceSpan {
    std::uint32_t offset{0};
    std::uint32_t length{0};
};

enum class UnaryOp : std::uint8_t {
    Plus,        // +x
    Negate,      // -x
    LogicalNot,  // !x, NOT x
    BitwiseNot   // ~x
};

enum class BinaryOp : std::uint8_t {
    Power,        // ^
    Multiply,     // *
    Divide,       // /
    Modulo,       // %
    Add,          // +
    Subtract,     // -
    ShiftLeft,    // <<
    ShiftRight,   // >>
    Less,         // <
    LessEqual,    // <=
    Greater,      // >
    GreaterEqual, // >=
    Equal,        // ==, =
    NotEqual,     // !=, <>
    BitwiseAnd,   // &   (App. A also lists & as logical AND; VM defines semantics)
    Xor,          // XOR (App. A lists XOR under Boolean Expressions)
    BitwiseOr,    // |   (App. A also lists | as logical OR; VM defines semantics)
    LogicalAnd,   // &&, AND
    LogicalOr     // ||, OR
};

// --- Node payloads -----------------------------------------------------------

struct NumberLit {
    double value{0.0};
    std::int64_t integer{0};
    bool is_integer{false};  // true when written without '.' or exponent
    std::string text;        // raw lexeme as written in the source
};

struct StringLit {
    std::string value;  // decoded contents (without quotes)
};

struct VariableRef {
    std::string name;  // canonical uppercase identifier (e.g. "X", "A1", "_5")
};

struct ExprNode;
using ExprPtr = std::unique_ptr<ExprNode>;

struct UnaryExpr {
    UnaryOp op{UnaryOp::Plus};
    ExprPtr operand;
};

struct BinaryExpr {
    BinaryOp op{BinaryOp::Add};
    ExprPtr lhs;
    ExprPtr rhs;
};

struct TernaryExpr {  // condition ? when_true : when_false   (tier 13)
    ExprPtr condition;
    ExprPtr when_true;
    ExprPtr when_false;
};

struct IfExpr {  // IF(condition, when_true, when_false)     (tier 14)
    ExprPtr condition;
    ExprPtr when_true;
    ExprPtr when_false;
};

struct CallExpr {
    std::string callee;         // canonical lowercase name (e.g. "sin", "sum")
    std::vector<ExprPtr> args;  // empty for zero-argument functions such as pi()
};

struct RangeExpr {  // a..z, _1.._5 — only valid as an interval-stat argument
    ExprPtr first;  // VariableRef
    ExprPtr last;   // VariableRef
};

enum class NodeKind : std::uint8_t {
    Number,
    String,
    Variable,
    Unary,
    Binary,
    Ternary,
    If,
    Call,
    Range
};

struct ExprNode {
    using Payload = std::variant<NumberLit, StringLit, VariableRef, UnaryExpr, BinaryExpr,
                                 TernaryExpr, IfExpr, CallExpr, RangeExpr>;

    Payload payload;
    SourceSpan span{};

    template <class T>
    explicit ExprNode(T&& value, SourceSpan s) : payload(std::forward<T>(value)), span(s) {}

    // Tears the subtree down iteratively: the implicit destructor would
    // recurse once per tree level (a 1000-term a+b+c+... chain is 1000 levels
    // deep) and could overflow a small worker-thread stack.
    ~ExprNode();
    ExprNode(const ExprNode&) = delete;
    ExprNode& operator=(const ExprNode&) = delete;
    ExprNode(ExprNode&&) = delete;
    ExprNode& operator=(ExprNode&&) = delete;

    [[nodiscard]] NodeKind kind() const noexcept;

    template <class T>
    [[nodiscard]] bool is() const noexcept {
        return std::holds_alternative<T>(payload);
    }
    template <class T>
    [[nodiscard]] const T& as() const {
        return std::get<T>(payload);
    }
    template <class T>
    [[nodiscard]] T& as() {
        return std::get<T>(payload);
    }
};

[[nodiscard]] std::string_view node_kind_name(NodeKind kind) noexcept;
[[nodiscard]] std::string_view unary_op_name(UnaryOp op) noexcept;
[[nodiscard]] std::string_view binary_op_name(BinaryOp op) noexcept;

// ASCII case folding (locale independent): variables uppercase, functions lowercase.
[[nodiscard]] std::string canonical_identifier(std::string_view name);
[[nodiscard]] std::string canonical_function_name(std::string_view name);

// Tree walkers must not recurse along the left spine of binary-operator
// chains: `a+b+c+...` parses into a left-deep tree whose height is the chain
// length (up to the parser's chain cap), while the parser only bounds the
// recursion depth of walkers that iterate along that spine. This helper
// returns the chain rooted at `top` from the outermost operator to the
// innermost one; the innermost node's `lhs` is the first operand of the
// chain (and is not a BinaryExpr). Typical use:
//
//     const auto spine = binary_left_spine(node);
//     visit(*spine.back()->lhs);                       // recursion: +1 level
//     for (auto it = spine.rbegin(); it != spine.rend(); ++it)
//         visit(*(*it)->rhs);                          // recursion: +1 level
//
// Precondition: `top` holds a BinaryExpr.
[[nodiscard]] std::vector<const BinaryExpr*> binary_left_spine(const ExprNode& top);

// S-expression rendering of the AST; mainly for diagnostics and tests.
// Examples: "(+ X 2)", "(^ X 2)", "(IF (> X 0) 1 0)".
[[nodiscard]] std::string dump_ast(const ExprNode& node);

}  // namespace gs::expr
