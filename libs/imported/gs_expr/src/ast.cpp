#include "ast.hpp"

#include <type_traits>
#include <utility>
#include <vector>
#include <string>
#include <string_view>
#include <variant>

namespace gs::expr {

namespace {

// Moves every direct child of `node` into `out`, leaving `node` childless.
void detach_children(ExprNode& node, std::vector<ExprPtr>& out) {
    std::visit(
        [&out](auto& p) {
            using T = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<T, UnaryExpr>) {
                if (p.operand) out.push_back(std::move(p.operand));
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                if (p.lhs) out.push_back(std::move(p.lhs));
                if (p.rhs) out.push_back(std::move(p.rhs));
            } else if constexpr (std::is_same_v<T, TernaryExpr> || std::is_same_v<T, IfExpr>) {
                if (p.condition) out.push_back(std::move(p.condition));
                if (p.when_true) out.push_back(std::move(p.when_true));
                if (p.when_false) out.push_back(std::move(p.when_false));
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                for (auto& a : p.args) {
                    if (a) out.push_back(std::move(a));
                }
                p.args.clear();
            } else if constexpr (std::is_same_v<T, RangeExpr>) {
                if (p.first) out.push_back(std::move(p.first));
                if (p.last) out.push_back(std::move(p.last));
            }
        },
        node.payload);
}

[[nodiscard]] bool has_children(const ExprNode& node) noexcept {
    return !(node.is<NumberLit>() || node.is<StringLit>() || node.is<VariableRef>());
}

}  // namespace

ExprNode::~ExprNode() {
    if (!has_children(*this) || payload.valueless_by_exception()) return;
    // Flatten the subtree into a worklist so that no node is destroyed while
    // it still owns children: every nested ~ExprNode() then returns at once
    // and the native stack stays flat however deep the tree is.
    try {
        std::vector<ExprPtr> pending;
        detach_children(*this, pending);
        while (!pending.empty()) {
            ExprPtr n = std::move(pending.back());
            pending.pop_back();
            if (has_children(*n)) detach_children(*n, pending);
            // `n` is destroyed here with no children left.
        }
    } catch (...) {
        // Out of memory while growing the worklist: whatever is still attached
        // is released by the members' own (recursive) destructors.
    }
}

std::vector<const BinaryExpr*> binary_left_spine(const ExprNode& top) {
    std::vector<const BinaryExpr*> spine;
    const ExprNode* n = &top;
    while (n != nullptr && n->is<BinaryExpr>()) {
        const BinaryExpr& b = n->as<BinaryExpr>();
        spine.push_back(&b);
        n = b.lhs.get();
    }
    return spine;
}

NodeKind ExprNode::kind() const noexcept {
    return std::visit(
        [](const auto& p) noexcept -> NodeKind {
            using T = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<T, NumberLit>) {
                return NodeKind::Number;
            } else if constexpr (std::is_same_v<T, StringLit>) {
                return NodeKind::String;
            } else if constexpr (std::is_same_v<T, VariableRef>) {
                return NodeKind::Variable;
            } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                return NodeKind::Unary;
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                return NodeKind::Binary;
            } else if constexpr (std::is_same_v<T, TernaryExpr>) {
                return NodeKind::Ternary;
            } else if constexpr (std::is_same_v<T, IfExpr>) {
                return NodeKind::If;
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                return NodeKind::Call;
            } else {
                return NodeKind::Range;
            }
        },
        payload);
}

std::string_view node_kind_name(NodeKind kind) noexcept {
    switch (kind) {
        case NodeKind::Number:   return "Number";
        case NodeKind::String:   return "String";
        case NodeKind::Variable: return "Variable";
        case NodeKind::Unary:    return "Unary";
        case NodeKind::Binary:   return "Binary";
        case NodeKind::Ternary:  return "Ternary";
        case NodeKind::If:       return "If";
        case NodeKind::Call:     return "Call";
        case NodeKind::Range:    return "Range";
    }
    return "Unknown";
}

std::string_view unary_op_name(UnaryOp op) noexcept {
    switch (op) {
        case UnaryOp::Plus:       return "+";
        case UnaryOp::Negate:     return "-";
        case UnaryOp::LogicalNot: return "!";
        case UnaryOp::BitwiseNot: return "~";
    }
    return "?";
}

std::string_view binary_op_name(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::Power:        return "^";
        case BinaryOp::Multiply:     return "*";
        case BinaryOp::Divide:       return "/";
        case BinaryOp::Modulo:       return "%";
        case BinaryOp::Add:          return "+";
        case BinaryOp::Subtract:     return "-";
        case BinaryOp::ShiftLeft:    return "<<";
        case BinaryOp::ShiftRight:   return ">>";
        case BinaryOp::Less:         return "<";
        case BinaryOp::LessEqual:    return "<=";
        case BinaryOp::Greater:      return ">";
        case BinaryOp::GreaterEqual: return ">=";
        case BinaryOp::Equal:        return "=";
        case BinaryOp::NotEqual:     return "<>";
        case BinaryOp::BitwiseAnd:   return "&";
        case BinaryOp::Xor:          return "XOR";
        case BinaryOp::BitwiseOr:    return "|";
        case BinaryOp::LogicalAnd:   return "AND";
        case BinaryOp::LogicalOr:    return "OR";
    }
    return "?";
}

std::string canonical_identifier(std::string_view name) {
    std::string out(name);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

std::string canonical_function_name(std::string_view name) {
    std::string out(name);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string dump_ast(const ExprNode& node) {
    return std::visit(
        [](const auto& p) -> std::string {
            using T = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<T, NumberLit>) {
                return p.text;
            } else if constexpr (std::is_same_v<T, StringLit>) {
                std::string out = "\"";
                for (char c : p.value) {
                    switch (c) {
                        case '"': out += "\\\""; break;
                        case '\\': out += "\\\\"; break;
                        case '\n': out += "\\n"; break;
                        case '\t': out += "\\t"; break;
                        case '\r': out += "\\r"; break;
                        default: out.push_back(c); break;
                    }
                }
                out.push_back('"');
                return out;
            } else if constexpr (std::is_same_v<T, VariableRef>) {
                return p.name;
            } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                return std::string("(") + std::string(unary_op_name(p.op)) + " " +
                       dump_ast(*p.operand) + ")";
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                // Iterate along the left spine (see binary_left_spine()).
                std::vector<const BinaryExpr*> spine;
                for (const BinaryExpr* b = &p; b != nullptr;
                     b = b->lhs->template is<BinaryExpr>() ? &b->lhs->template as<BinaryExpr>()
                                                           : nullptr) {
                    spine.push_back(b);
                }
                std::string out;
                for (const BinaryExpr* b : spine) {
                    out += "(";
                    out += binary_op_name(b->op);
                    out += " ";
                }
                out += dump_ast(*spine.back()->lhs);
                for (auto it = spine.rbegin(); it != spine.rend(); ++it) {
                    out += " ";
                    out += dump_ast(*(*it)->rhs);
                    out += ")";
                }
                return out;
            } else if constexpr (std::is_same_v<T, TernaryExpr>) {
                return std::string("(?: ") + dump_ast(*p.condition) + " " +
                       dump_ast(*p.when_true) + " " + dump_ast(*p.when_false) + ")";
            } else if constexpr (std::is_same_v<T, IfExpr>) {
                return std::string("(IF ") + dump_ast(*p.condition) + " " +
                       dump_ast(*p.when_true) + " " + dump_ast(*p.when_false) + ")";
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                std::string out = "(" + p.callee;
                for (const auto& arg : p.args) {
                    out += " ";
                    out += dump_ast(*arg);
                }
                out += ")";
                return out;
            } else {
                return std::string("(.. ") + dump_ast(*p.first) + " " + dump_ast(*p.last) + ")";
            }
        },
        node.payload);
}

}  // namespace gs::expr
