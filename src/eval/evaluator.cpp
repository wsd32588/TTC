#include "eval/evaluator.hpp"

#include "ast/expr.hpp"
#include "eval/arithmetic.hpp"

namespace eval {
namespace {
using Value = std::int64_t;

CodeResult<Value> eval_unary(TokenKind op, Value rhs) noexcept {
    switch (op) {
    case TokenKind::Plus:  return CodeResult<Value>::Ok(rhs);
    case TokenKind::Minus: return neg(rhs);
    case TokenKind::Bang:  return CodeResult<Value>::Ok(rhs == 0);
    case TokenKind::Tilde: return CodeResult<Value>::Ok(~rhs);
    default: return make_error_code(EvalError::InvalidOperator);
    }
}

CodeResult<Value> eval_binary(TokenKind op, Value lhs, Value rhs) noexcept {
    switch (op) {
    case TokenKind::Plus:   return add(lhs, rhs);
    case TokenKind::Minus:  return sub(lhs, rhs);
    case TokenKind::Star:   return mul(lhs, rhs);
    case TokenKind::Slash:  return eval::div(lhs, rhs);
    case TokenKind::Modulo: return mod(lhs, rhs);
    default: return make_error_code(EvalError::InvalidOperator);
    }
}

CodeResult<Value> run_stack(const Expr* root, EvalContext& ctx) noexcept {
    ctx.work.push_back({root});
    while (!ctx.work.empty()) {
        EvalFrame& frame = ctx.work.back();
        const Expr* node = frame.node;
        if (!node) return make_error_code(EvalError::NullNode);

        if (!frame.operands_ready) {
            switch (node->kind) {
            case ExprKind::Integer:
                ctx.values.push_back(node->integer_value);
                ctx.work.pop_back();
                continue;
            case ExprKind::Unary:
            case ExprKind::Binary:
                // 扩容可能使 frame 失效。先标记父节点，再按求值顺序的逆序入栈。
                frame.operands_ready = true;
                ctx.work.push_back({node->rhs});
                if (node->kind == ExprKind::Binary) {
                    ctx.work.push_back({node->lhs});
                }
                continue;
            default:
                return make_error_code(EvalError::InvalidExpression);
            }
        }

        ctx.work.pop_back();
        const Value rhs = ctx.values.back();
        if (node->kind == ExprKind::Unary) {
            ctx.values.back() = TRY(eval_unary(node->op, rhs));
        } else {
            ctx.values.pop_back();
            const Value lhs = ctx.values.back();
            ctx.values.back() = TRY(eval_binary(node->op, lhs, rhs));
        }
    }
    return CodeResult<Value>::Ok(ctx.values.back());
}
} // namespace

CodeResult<std::int64_t> eval_expr(const Expr* root) noexcept {
    if (!root) return make_error_code(EvalError::NullNode);

    switch (root->kind) {
    case ExprKind::Integer:
        return CodeResult<Value>::Ok(root->integer_value);
    case ExprKind::Unary: {
        const Value rhs = TRY(eval_expr(root->rhs));
        return eval_unary(root->op, rhs);
    }
    case ExprKind::Binary: {
        const Value lhs = TRY(eval_expr(root->lhs));
        const Value rhs = TRY(eval_expr(root->rhs));
        return eval_binary(root->op, lhs, rhs);
    }
    }
    return make_error_code(EvalError::InvalidExpression);
}

CodeResult<std::int64_t> stack_eval(const Expr* root, EvalContext& ctx) noexcept {
    // 即使 run_stack 内的 TRY 提前返回，也释放对本棵树的引用并保留容量。
    auto result = run_stack(root, ctx);
    ctx.clear();
    return result;
}

} // namespace eval
