#include "parser.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstddef>

#include "lexer.hpp"

namespace gs::expr {

namespace {

using core::Error;
using core::ErrorCode;
using core::make_error;
using core::Result;
using core::unexpected;

[[nodiscard]] std::string detail_at(std::size_t offset) {
    return "at offset " + std::to_string(offset);
}

// ---------------------------------------------------------------------------
//  Stack-safety limits.
//
//  Expressions are parsed, compiled and evaluated on worker threads whose
//  native stack may be as small as 512 KiB-1 MiB (lld-linked Windows
//  executables, macOS secondary threads), so every recursive step is bounded
//  here. The limits are sized so that even an unoptimised build needs well
//  under 256 KiB for the deepest accepted input (measured with GCC 16 on
//  x86-64: about 115 KiB to parse and 205 KiB to evaluate at -O0, about
//  105 KiB for either at -O2); tests/unit/test_review_expr_hardening.cpp
//  runs the limit cases on a deliberately small thread stack to keep it that
//  way.
//
//  * kMaxNestingDepth bounds the parser's own recursion. One level is spent
//    per '(' group, function-call / IF argument, ternary branch and
//    right-associative '^' operand. The binary operator tiers are parsed with
//    an explicit operator stack (no recursion per precedence tier), prefix
//    operators are collected iteratively, and the recursive functions return
//    a bare pointer (the error lives in the parser object), so one level
//    costs at most five small frames.
//
//  * kMaxWalkDepth bounds the recursion of the tree walkers (bytecode
//    compiler, worksheet evaluator, dump_ast). They all iterate along the
//    left spine of binary-operator chains (see binary_left_spine()), so a
//    chain a+b+c+... costs ONE level regardless of its length; a level is
//    spent per unary operator, per right-hand operand that is itself an
//    operator, and per call / conditional argument.
//
//  * kMaxTreeHeight is a sanity cap on the true height of the tree, i.e. in
//    practice the length of a left-associative operator chain. It is not a
//    stack-safety limit (chains are walked iteratively and ExprNode's
//    destructor is iterative).
// ---------------------------------------------------------------------------
constexpr std::size_t kMaxNestingDepth = 128;
constexpr std::size_t kMaxWalkDepth = 128;
constexpr std::size_t kMaxTreeHeight = 1024;

// Keeps cold, string-heavy helpers out of the recursive frames.
#if defined(__GNUC__) || defined(__clang__)
#define GS_EXPR_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define GS_EXPR_NOINLINE __declspec(noinline)
#else
#define GS_EXPR_NOINLINE
#endif

// Binding strength of the left-associative binary operator tiers (Appendix A
// tiers 3..12); a larger number binds tighter, 0 means "not a binary
// operator". '^' (tier 2) is right-associative and handled in parse_operand().
struct BinaryOpInfo {
    BinaryOp op{BinaryOp::Add};
    int prec{0};
};

[[nodiscard]] BinaryOpInfo binary_op_info(TokenKind k) noexcept {
    switch (k) {
        case TokenKind::PipePipe:
        case TokenKind::Or:           return {BinaryOp::LogicalOr, 1};
        case TokenKind::AmpAmp:
        case TokenKind::And:          return {BinaryOp::LogicalAnd, 2};
        case TokenKind::Pipe:         return {BinaryOp::BitwiseOr, 3};
        case TokenKind::Xor:          return {BinaryOp::Xor, 4};
        case TokenKind::Amp:          return {BinaryOp::BitwiseAnd, 5};
        case TokenKind::EqualEqual:
        case TokenKind::Equal:        return {BinaryOp::Equal, 6};
        case TokenKind::NotEqual:     return {BinaryOp::NotEqual, 6};
        case TokenKind::Less:         return {BinaryOp::Less, 7};
        case TokenKind::LessEqual:    return {BinaryOp::LessEqual, 7};
        case TokenKind::Greater:      return {BinaryOp::Greater, 7};
        case TokenKind::GreaterEqual: return {BinaryOp::GreaterEqual, 7};
        case TokenKind::ShiftLeft:    return {BinaryOp::ShiftLeft, 8};
        case TokenKind::ShiftRight:   return {BinaryOp::ShiftRight, 8};
        case TokenKind::Plus:         return {BinaryOp::Add, 9};
        case TokenKind::Minus:        return {BinaryOp::Subtract, 9};
        case TokenKind::Star:         return {BinaryOp::Multiply, 10};
        case TokenKind::Slash:        return {BinaryOp::Divide, 10};
        case TokenKind::Percent:      return {BinaryOp::Modulo, 10};
        default:                      return {};
    }
}

struct PrefixOpInfo {
    UnaryOp op{UnaryOp::Plus};
    bool valid{false};
};

[[nodiscard]] PrefixOpInfo prefix_op_info(TokenKind k) noexcept {
    switch (k) {
        case TokenKind::Plus:  return {UnaryOp::Plus, true};
        case TokenKind::Minus: return {UnaryOp::Negate, true};
        case TokenKind::Bang:
        case TokenKind::Not:   return {UnaryOp::LogicalNot, true};
        case TokenKind::Tilde: return {UnaryOp::BitwiseNot, true};
        default:               return {};
    }
}

// Recursive-descent / operator-precedence parser.
//
// Error convention: every parse_* / make_* member returns a null ExprPtr on
// failure after recording the diagnostic in error_ (first error wins). This
// keeps the recursive frames down to a few pointers; run() converts to
// Result<ExprPtr> once at the top.
class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

    [[nodiscard]] Result<ExprPtr> run() {
        ExprPtr expr = parse_expr();
        if (!expr) return unexpected(std::move(error_));
        if (peek().kind != TokenKind::End) {
            const Token& t = peek();
            return unexpected(make_error(ErrorCode::ParseError,
                                         "unexpected token " + std::string(token_kind_name(t.kind)) +
                                             (t.lexeme.empty() ? std::string() : " '" + t.lexeme + "'") +
                                             " after expression",
                                         detail_at(t.span.offset)));
        }
        return expr;
    }

private:
    [[nodiscard]] const Token& peek(std::size_t ahead = 0) const noexcept {
        const std::size_t idx = pos_ + ahead;
        return idx < tokens_.size() ? tokens_[idx] : tokens_.back();
    }
    [[nodiscard]] bool at(TokenKind kind) const noexcept { return peek().kind == kind; }
    const Token& advance() noexcept {
        const Token& t = peek();
        if (pos_ + 1 < tokens_.size()) ++pos_;
        return t;
    }

    // --- Diagnostics (cold) --------------------------------------------------
    // Records a ParseError located at `t` and returns the null "failed" value.
    GS_EXPR_NOINLINE ExprPtr fail(std::string_view message, const Token& t) {
        if (error_.code == ErrorCode::Ok) {
            error_ = make_error(ErrorCode::ParseError, std::string(message),
                                detail_at(t.span.offset));
        }
        return nullptr;
    }

    GS_EXPR_NOINLINE ExprPtr fail_keyword_as_variable(const Token& t) {
        return fail("reserved keyword '" + std::string(token_kind_name(t.kind)) +
                        "' cannot be used as a variable name",
                    t);
    }

    GS_EXPR_NOINLINE ExprPtr fail_expected_expression(const Token& t) {
        return fail("expected expression, found " + std::string(token_kind_name(t.kind)), t);
    }

    GS_EXPR_NOINLINE ExprPtr fail_depth() {
        return fail("expression is nested too deeply (limit " + std::to_string(kMaxNestingDepth) +
                        " nesting levels, " + std::to_string(kMaxTreeHeight) +
                        " chained operators)",
                    peek());
    }

    // Consumes `kind` or records `message` at the current token.
    [[nodiscard]] bool expect(TokenKind kind, const char* message) {
        if (at(kind)) {
            advance();
            return true;
        }
        (void)fail(message, peek());
        return false;
    }

    // RAII nesting guard: increments depth_ for the lifetime of a recursive
    // parse step. ok() is false when the limit is exceeded.
    class DepthGuard {
    public:
        explicit DepthGuard(Parser& p) noexcept : p_(p) { ++p_.depth_; }
        ~DepthGuard() { --p_.depth_; }
        DepthGuard(const DepthGuard&) = delete;
        DepthGuard& operator=(const DepthGuard&) = delete;
        [[nodiscard]] bool ok() const noexcept {
            return p_.depth_ <= kMaxNestingDepth;
        }
    private:
        Parser& p_;
    };

    // Depth bookkeeping of a subtree built by this parser.
    //   height: true tree height (leaves are 1).
    //   walk:   recursion depth of a walker that iterates along the left
    //           spine of binary chains (see kMaxWalkDepth).
    struct NodeDepth {
        std::uint32_t height{1};
        std::uint32_t walk{1};
    };

    [[nodiscard]] NodeDepth depth_of(const ExprPtr& p) const {
        const auto it = depths_.find(p.get());
        return it == depths_.end() ? NodeDepth{} : it->second;
    }

    // Depth of a node whose children are all visited recursively.
    [[nodiscard]] static NodeDepth above(std::initializer_list<NodeDepth> children) noexcept {
        NodeDepth d{0, 0};
        for (const NodeDepth& c : children) {
            d.height = std::max(d.height, c.height);
            d.walk = std::max(d.walk, c.walk);
        }
        return NodeDepth{d.height + 1, d.walk + 1};
    }

    // Records the depth of a freshly built interior node; fails when the tree
    // would exceed kMaxTreeHeight / kMaxWalkDepth.
    [[nodiscard]] ExprPtr finish_node(ExprPtr node, NodeDepth d) {
        if (d.height > kMaxTreeHeight || d.walk > kMaxWalkDepth) return fail_depth();
        depths_[node.get()] = d;
        return node;
    }

    // --- Node builders (kept out of the recursive functions so their
    //     temporaries do not enlarge the recursive frames) --------------------
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr make_binary(BinaryOp op, ExprPtr lhs, ExprPtr rhs) {
        const NodeDepth dl = depth_of(lhs);
        const NodeDepth dr = depth_of(rhs);
        NodeDepth d;
        d.height = std::max(dl.height, dr.height) + 1;
        // Walkers descend the left spine of binary nodes in a loop: a binary
        // left operand shares the frame of its parent, everything else costs
        // one more level.
        d.walk = lhs->is<BinaryExpr>() ? std::max(dl.walk, dr.walk + 1)
                                       : std::max(dl.walk, dr.walk) + 1;
        const SourceSpan span{lhs->span.offset,
                              static_cast<std::uint32_t>(rhs->span.offset + rhs->span.length -
                                                         lhs->span.offset)};
        return finish_node(std::make_unique<ExprNode>(
                               BinaryExpr{op, std::move(lhs), std::move(rhs)}, span),
                           d);
    }

    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr make_unary(UnaryOp op, std::uint32_t op_offset,
                                                      ExprPtr operand) {
        const NodeDepth d = above({depth_of(operand)});
        const SourceSpan span{op_offset,
                              static_cast<std::uint32_t>(operand->span.offset +
                                                         operand->span.length - op_offset)};
        return finish_node(std::make_unique<ExprNode>(UnaryExpr{op, std::move(operand)}, span),
                           d);
    }

    template <class Conditional>
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr make_conditional(ExprPtr cond, ExprPtr when_true,
                                                            ExprPtr when_false, SourceSpan span) {
        const NodeDepth d = above({depth_of(cond), depth_of(when_true), depth_of(when_false)});
        return finish_node(std::make_unique<ExprNode>(
                               Conditional{std::move(cond), std::move(when_true),
                                           std::move(when_false)},
                               span),
                           d);
    }

    // --- Tier 14: IF(cond, a, b) and tier 13: cond ? a : b -------------------
    // IF(...) is delimited by parentheses and parsed as a primary expression in
    // parse_primary(), so it participates cleanly inside compound expressions
    // (e.g., IF(x > 0, 1, 0) + 10, IF(a, b, c) * 2, IF(a, 1, 0) == 1).
    //
    // parse_expr() is the single entry point for a full (sub)expression and
    // the only place that spends a nesting level for '(' groups, call / IF
    // arguments and ternary branches.
    [[nodiscard]] ExprPtr parse_expr() {
        const DepthGuard guard(*this);
        if (!guard.ok()) return fail_depth();

        ExprPtr cond = parse_binary();
        if (!cond || !at(TokenKind::Question)) return cond;

        advance();  // '?'
        ExprPtr when_true = parse_expr();  // permits nested IF / ternary
        if (!when_true) return nullptr;
        if (!expect(TokenKind::Colon, "expected ':' in conditional expression")) return nullptr;
        ExprPtr when_false = parse_expr();  // right associative
        if (!when_false) return nullptr;
        const SourceSpan span{cond->span.offset,
                              static_cast<std::uint32_t>(when_false->span.offset +
                                                         when_false->span.length -
                                                         cond->span.offset)};
        return make_conditional<TernaryExpr>(std::move(cond), std::move(when_true),
                                             std::move(when_false), span);
    }

    // Parses: IF '(' expr ',' expr ',' expr ')'
    // Precondition: current token is TokenKind::If.
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr parse_if_form() {
        const std::uint32_t if_offset = advance().span.offset;
        if (!at(TokenKind::LParen)) return fail("'IF' must be followed by '('", peek());
        advance();  // '('
        ExprPtr cond = parse_expr();  // allows nesting, e.g. IF(a, IF(b,1,2), 3)
        if (!cond) return nullptr;
        if (!expect(TokenKind::Comma, "expected ',' after IF condition")) return nullptr;
        ExprPtr when_true = parse_expr();
        if (!when_true) return nullptr;
        if (!expect(TokenKind::Comma, "expected ',' after IF true value")) return nullptr;
        ExprPtr when_false = parse_expr();
        if (!when_false) return nullptr;
        const std::size_t rparen_idx = pos_;
        if (!expect(TokenKind::RParen, "expected ')' to close IF(")) return nullptr;
        const Token& rparen = tokens_[rparen_idx];
        const SourceSpan span{if_offset,
                              static_cast<std::uint32_t>(rparen.span.offset + rparen.span.length -
                                                         if_offset)};
        return make_conditional<IfExpr>(std::move(cond), std::move(when_true),
                                        std::move(when_false), span);
    }

    // --- Tiers 12..3: || && | XOR & (== != <> =) (< > <= >=) (<< >>) (+ -)
    //     (* / %) — all left-associative ---------------------------------------
    // Operator-precedence parsing with an explicit (heap) stack of pending
    // left operands: one native frame handles every tier, where a
    // recursive-descent ladder would nest eleven frames per '(' level.
    [[nodiscard]] ExprPtr parse_binary() {
        struct Pending {
            ExprPtr lhs;
            BinaryOp op;
            int prec;
        };
        std::vector<Pending> pending;  // allocates only when an operator is seen

        ExprPtr cur = parse_operand();
        if (!cur) return nullptr;
        while (true) {
            const BinaryOpInfo info = binary_op_info(peek().kind);
            // Reduce every pending operator that binds at least as tightly as
            // the incoming one (left associativity). info.prec == 0 (no
            // operator follows) reduces everything.
            while (!pending.empty() && pending.back().prec >= info.prec) {
                cur = make_binary(pending.back().op, std::move(pending.back().lhs),
                                  std::move(cur));
                pending.pop_back();
                if (!cur) return nullptr;
            }
            if (info.prec == 0) break;
            advance();  // operator
            ExprPtr rhs = parse_operand();
            if (!rhs) return nullptr;
            pending.push_back(Pending{std::move(cur), info.op, info.prec});
            cur = std::move(rhs);
        }
        return cur;
    }

    // --- Tier 1: prefix ! NOT ~ + -   and tier 2: ^ (right associative) -----
    // Unary sits below ^ so -x^2 parses as -(x^2), matching mathematical
    // usage; unary operators are allowed on the exponent side, so 2^-3 is
    // 2^(-3). Prefix operators are collected in a loop (no recursion per
    // operator); the walk-depth check in finish_node() rejects absurdly long
    // runs.
    [[nodiscard]] ExprPtr parse_operand() {
        struct Prefix {
            UnaryOp op;
            std::uint32_t offset;
        };
        std::vector<Prefix> prefixes;  // allocates only when a prefix operator is seen
        while (true) {
            const PrefixOpInfo info = prefix_op_info(peek().kind);
            if (!info.valid) break;
            if (prefixes.size() >= kMaxWalkDepth) return fail_depth();
            prefixes.push_back(Prefix{info.op, peek().span.offset});
            advance();
        }

        ExprPtr node = parse_primary();
        if (!node) return nullptr;

        // Range expression a..b or _1.._5 becomes a RangeExpr. Only meaningful
        // as an interval-stat argument; the compiler/VM rejects it elsewhere.
        if (at(TokenKind::Range)) {
            node = parse_range_tail(std::move(node));
            if (!node) return nullptr;
        }

        if (at(TokenKind::Caret)) {
            advance();  // '^'
            const DepthGuard guard(*this);
            if (!guard.ok()) return fail_depth();
            ExprPtr exponent = parse_operand();  // right associative: a^b^c is a^(b^c)
            if (!exponent) return nullptr;
            node = make_binary(BinaryOp::Power, std::move(node), std::move(exponent));
            if (!node) return nullptr;
        }

        for (auto it = prefixes.rbegin(); it != prefixes.rend(); ++it) {
            node = make_unary(it->op, it->offset, std::move(node));
            if (!node) return nullptr;
        }
        return node;
    }

    // Precondition: current token is TokenKind::Range; `first` was just parsed.
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr parse_range_tail(ExprPtr first) {
        const Token& range_tok = advance();
        if (!first->is<VariableRef>()) {
            return fail("range operator '..' requires variable endpoints", range_tok);
        }
        ExprPtr last = parse_primary();
        if (!last) return nullptr;
        if (!last->is<VariableRef>()) {
            return fail("range operator '..' requires variable endpoints", range_tok);
        }
        const SourceSpan span{first->span.offset,
                              static_cast<std::uint32_t>(last->span.offset + last->span.length -
                                                         first->span.offset)};
        const NodeDepth d = above({depth_of(first), depth_of(last)});
        return finish_node(std::make_unique<ExprNode>(
                               RangeExpr{std::move(first), std::move(last)}, span),
                           d);
    }

    // --- Primary -------------------------------------------------------------
    [[nodiscard]] ExprPtr parse_primary() {
        const Token& t = peek();
        switch (t.kind) {
            case TokenKind::Number:
            case TokenKind::String:
                return parse_leaf();
            case TokenKind::Identifier:
                return peek(1).kind == TokenKind::LParen ? parse_call() : parse_leaf();
            case TokenKind::LParen: {
                const std::uint32_t open_offset = advance().span.offset;
                ExprPtr inner = parse_expr();
                if (!inner) return nullptr;
                if (!expect(TokenKind::RParen, "expected ')'")) return nullptr;
                // Keep the inner node but widen its span to include parentheses.
                const Token& close = tokens_[pos_ - 1];
                inner->span = SourceSpan{open_offset,
                                         static_cast<std::uint32_t>(close.span.offset +
                                                                    close.span.length -
                                                                    open_offset)};
                return inner;
            }
            case TokenKind::If:
                // IF(...) may also appear in operand position (e.g. 1 + IF(a,b,c)).
                if (peek(1).kind == TokenKind::LParen) return parse_if_form();
                return fail("reserved keyword 'IF' cannot be used as a variable name", t);
            case TokenKind::And:
            case TokenKind::Or:
            case TokenKind::Xor:
            case TokenKind::Not:
                // Reserved keywords may not be used as variable names. (NOT in
                // prefix position was already consumed by parse_operand; AND/
                // OR/XOR only appear as binary operators.)
                return fail_keyword_as_variable(t);
            default:
                return fail_expected_expression(t);
        }
    }

    // Number / string literal or variable reference (leaf nodes).
    // Precondition: current token is Number, String or Identifier.
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr parse_leaf() {
        const Token& tok = advance();
        if (tok.kind == TokenKind::Number) {
            NumberLit lit;
            lit.value = tok.number;
            lit.integer = tok.integer;
            lit.is_integer = tok.is_integer;
            lit.text = tok.lexeme;
            return std::make_unique<ExprNode>(std::move(lit), tok.span);
        }
        if (tok.kind == TokenKind::String) {
            StringLit lit;
            lit.value = tok.lexeme;
            return std::make_unique<ExprNode>(std::move(lit), tok.span);
        }
        VariableRef var;
        var.name = canonical_identifier(tok.lexeme);
        return std::make_unique<ExprNode>(std::move(var), tok.span);
    }

    // Precondition: current token is the callee Identifier, followed by '('.
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr parse_call() {
        const std::size_t name_idx = pos_;
        advance();  // callee
        advance();  // '('
        std::vector<ExprPtr> args;
        NodeDepth dmax{0, 0};
        if (!at(TokenKind::RParen)) {
            while (true) {
                ExprPtr arg = parse_expr();
                if (!arg) return nullptr;
                const NodeDepth d = depth_of(arg);
                dmax.height = std::max(dmax.height, d.height);
                dmax.walk = std::max(dmax.walk, d.walk);
                args.push_back(std::move(arg));
                if (at(TokenKind::Comma)) {
                    advance();
                    continue;
                }
                break;
            }
        }
        if (!expect(TokenKind::RParen, "expected ')' after function arguments")) return nullptr;
        return make_call(name_idx, std::move(args), NodeDepth{dmax.height + 1, dmax.walk + 1});
    }

    // Precondition: the token before the current one is the call's ')'.
    [[nodiscard]] GS_EXPR_NOINLINE ExprPtr make_call(std::size_t name_idx,
                                                     std::vector<ExprPtr> args, NodeDepth d) {
        const Token& name_tok = tokens_[name_idx];
        const Token& close = tokens_[pos_ - 1];
        const SourceSpan span{name_tok.span.offset,
                              static_cast<std::uint32_t>(close.span.offset + close.span.length -
                                                         name_tok.span.offset)};
        CallExpr call;
        call.callee = canonical_function_name(name_tok.lexeme);
        call.args = std::move(args);
        return finish_node(std::make_unique<ExprNode>(std::move(call), span), d);
    }

    std::vector<Token> tokens_;
    std::size_t pos_{0};
    std::size_t depth_{0};  // current recursive nesting
    // Depths of interior nodes built so far, keyed by node address (nodes are
    // heap-allocated and stay put while the parse is in progress).
    std::unordered_map<const ExprNode*, NodeDepth> depths_;
    core::Error error_{};  // first diagnostic; valid when a parse step returned null
};

#undef GS_EXPR_NOINLINE

}  // namespace

Result<ExprPtr> parse(std::string_view src) {
    auto tokens = lex(src);
    if (!tokens) return unexpected(tokens.error());
    Parser parser(std::move(*tokens));
    return parser.run();
}

}  // namespace gs::expr
