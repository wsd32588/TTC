#pragma once

#include "eval_context.hpp"
#include "eval_error.hpp"
#include "lexer/token.hpp"

#include <cstdint>

class ExprTable;

namespace eval {


using Value = std::int64_t;

[[nodiscard]] CodeResult<IntegerValue> eval_expr(
    const ExprTable& table,
    ExprId root
) noexcept;

[[nodiscard]] CodeResult<IntegerValue> stack_eval(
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

template<std::integral T>
CodeResult<T> eval_binary(
    TokenKind op,
    T lhs,
    T rhs
) noexcept;

template<std::integral T>
CodeResult<T> eval_unary(
    TokenKind op,
    T rhs
) noexcept;

CodeResult<IntegerValue> eval_binary(
    TypeId type,
    TokenKind op,
    IntegerValue lhs,
    IntegerValue rhs
) noexcept;

CodeResult<IntegerValue> eval_unary(
    TypeId type,
    TokenKind op,
    IntegerValue rhs
) noexcept;
} // namespace eval
