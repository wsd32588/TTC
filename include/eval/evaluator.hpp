#pragma once

#include "eval_context.hpp"
#include "eval_error.hpp"

#include <cstdint>

struct Expr;

namespace eval {

[[nodiscard]] CodeResult<std::int64_t> eval_expr(const Expr* root) noexcept;

[[nodiscard]] CodeResult<std::int64_t> stack_eval(const Expr* root, EvalContext& ctx) noexcept;

} // namespace eval
