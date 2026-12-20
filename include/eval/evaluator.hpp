#pragma once

#include "eval_context.hpp"
#include "eval_error.hpp"
#include "lexer/token.hpp"

#include <cstdint>

class ExprTable;

namespace eval {

[[nodiscard]] CodeResult<std::int64_t> eval_expr(
    const ExprTable& table,
    ExprId root
) noexcept;

[[nodiscard]] CodeResult<std::int64_t> stack_eval(
    const ExprTable& table,
    ExprId root,
    EvalContext& ctx
) noexcept;

// 成功时返回是否有节点被替换。报错前已经完成的子树折叠会保留。
[[nodiscard]] CodeResult<bool> fold_expr(
    ExprTable& table,
    ExprId root,
    EvalContext& ctx
) noexcept;

[[nodiscard]]
CodeResult<std::int64_t> eval_unary(
    TokenKind op,
    std::int64_t rhs
) noexcept;

[[nodiscard]]
CodeResult<std::int64_t> eval_binary(
    TokenKind op,
    std::int64_t lhs,
    std::int64_t rhs
) noexcept;

} // namespace eval
