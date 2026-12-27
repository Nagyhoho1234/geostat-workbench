#pragma once
// =============================================================================
//  gs_expr/parser.hpp — Recursive-descent parser for the Appendix A
//  expression DSL with the 14-tier precedence table (Task T-009).
//
//  Precedence, tightest to loosest:
//      1.  !  NOT  ~  (and prefix + / -)      right
//      2.  ^                                    right
//      3.  *  /  %
//      4.  +  -
//      5.  <<  >>
//      6.  <  >  <=  >=
//      7.  ==  !=  <>  =
//      8.  &
//      9.  XOR
//     10.  |
//     11.  &&  AND
//     12.  ||  OR
//     13.  ?:                                   right
//     14.  IF(cond, when_true, when_false)
//
//  All other binary operators are left associative.
//  The reserved keywords AND/OR/XOR/NOT/IF are never accepted as variable names.
// =============================================================================

#include <string>
#include <string_view>

#include <gs/core/types.hpp>

#include "ast.hpp"

namespace gs::expr {

// Parses a complete expression. Trailing tokens, malformed syntax, unknown
// characters, and use of reserved keywords as variables all yield
// ErrorCode::ParseError.
[[nodiscard]] core::Result<ExprPtr> parse(std::string_view src);

// Convenience overload used by tests/tools: returns the AST via unique_ptr.
using ParseResult = core::Result<ExprPtr>;

}  // namespace gs::expr
