#include "eval/evaluator.hpp"

#include "ast/expr.hpp"
#include "eval/arithmetic.hpp"

namespace eval {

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

namespace {
// 每次只归约一个节点。无法折叠的子树仍由原编号引用。
CodeResult<bool> try_fold_node(ExprTable& table, ExprId id, EvalMode mode) noexcept {
    const Expr* node = table.get(id);
    if (!node) return make_error_code(EvalError::NullNode);
    switch (node->kind) {
    case ExprKind::Integer:
        return CodeResult<bool>::Ok(false);
    case ExprKind::Unary:
    case ExprKind::Binary:
        break;
    default:
        return make_error_code(EvalError::InvalidExpression);
    }

    const Expr* rhs = table.get(node->children.rhs);
    if (!rhs) return make_error_code(EvalError::NullNode);
    if (rhs->kind != ExprKind::Integer) return CodeResult<bool>::Ok(false);

    const Expr* lhs = nullptr;
    if (node->kind == ExprKind::Binary) {
        lhs = table.get(node->children.lhs);
        if (!lhs) return make_error_code(EvalError::NullNode);
        if (lhs->kind != ExprKind::Integer) return CodeResult<bool>::Ok(false);
    }

    const auto value = lhs ? eval_binary(node->op, lhs->integer_value, rhs->integer_value)
                           : eval_unary(node->op, rhs->integer_value);
    if (!value) {
        if (mode == EvalMode::Opportunistic &&
            (value.error() == EvalError::DivisionByZero || value.error() == EvalError::Overflow)) {
            return CodeResult<bool>::Ok(false);
        }
        return value.error();
    }
    if (!table.replace_with_integer(id, value.value())) {
        return make_error_code(EvalError::InvalidExpression);
    }
    return CodeResult<bool>::Ok(true);
}

// 按子节点编号遍历，子树访问完成后再处理父节点。
CodeResult<void> run_stack(const ExprTable& table, ExprId root, EvalContext& ctx,
                           auto&& finish) noexcept {
    ctx.work.push_back({root});
    while (!ctx.work.empty()) {
        EvalFrame& frame = ctx.work.back();
        const ExprId id = frame.node;
        const Expr* node = table.get(id);
        if (!node) return make_error_code(EvalError::NullNode);

        switch (frame.step) {
        case EvalStep::Enter:
            switch (node->kind) {
            case ExprKind::Integer:
                break;
            case ExprKind::Unary:
                frame.step = EvalStep::AfterRhs;
                ctx.work.push_back({node->children.rhs});
                continue;
            case ExprKind::Binary:
                frame.step = EvalStep::AfterLhs;
                ctx.work.push_back({node->children.lhs});
                continue;
            default:
                return make_error_code(EvalError::InvalidExpression);
            }
            break;
        case EvalStep::AfterLhs:
            frame.step = EvalStep::AfterRhs;
            ctx.work.push_back({node->children.rhs});
            continue;
        case EvalStep::AfterRhs:
            break;
        }

        ctx.work.pop_back();
        TRY_VOID(finish(id, *node));
    }
    return CodeResult<void>::Ok();
}
} // namespace

CodeResult<std::int64_t> eval_expr(const ExprTable& table, ExprId root) noexcept {
    const Expr* node = table.get(root);
    if (!node) return make_error_code(EvalError::NullNode);

    switch (node->kind) {
    case ExprKind::Integer:
        return CodeResult<Value>::Ok(node->integer_value);
    case ExprKind::Unary: {
        const Value rhs = TRY(eval_expr(table, node->children.rhs));
        return eval_unary(node->op, rhs);
    }
    case ExprKind::Binary: {
        const Value lhs = TRY(eval_expr(table, node->children.lhs));
        const Value rhs = TRY(eval_expr(table, node->children.rhs));
        return eval_binary(node->op, lhs, rhs);
    }
    }
    return make_error_code(EvalError::InvalidExpression);
}

CodeResult<std::int64_t> stack_eval(const ExprTable& table, ExprId root, EvalContext& ctx) noexcept {
    auto finish = [&](ExprId, const Expr& node) -> CodeResult<void> {
        if (node.kind == ExprKind::Integer) {
            ctx.values.push_back(node.integer_value);
        } else if (node.kind == ExprKind::Unary) {
            ctx.values.back() = TRY(eval_unary(node.op, ctx.values.back()));
        } else {
            const Value rhs = ctx.values.back();
            ctx.values.pop_back();
            ctx.values.back() = TRY(eval_binary(node.op, ctx.values.back(), rhs));
        }
        return CodeResult<void>::Ok();
    };

    auto status = run_stack(table, root, ctx, finish);
    auto result = status ? CodeResult<Value>::Ok(ctx.values.back())
                         : CodeResult<Value>::Err(status.error());
    ctx.clear();
    return result;
}

CodeResult<bool> fold_expr(ExprTable& table, ExprId root, EvalContext& ctx) noexcept {
    const Expr* node = table.get(root);
    if (!node) return make_error_code(EvalError::NullNode);

    bool changed = false;
    // 当前算术表达式的两个操作数都需要计算。短路运算符不能直接走这条路径。
    if (node->first.valid()) {
        for (auto i = node->first.index; i <= root.index; ++i) {
            changed |= TRY(try_fold_node(table, ExprId{i}, ctx.mode));
        }
    } else {
        auto finish = [&](ExprId id, const Expr&) -> CodeResult<void> {
            changed |= TRY(try_fold_node(table, id, ctx.mode));
            return CodeResult<void>::Ok();
        };
        auto status = run_stack(table, root, ctx, finish);
        ctx.clear();
        if (!status) return status.error();
    }
    return CodeResult<bool>::Ok(changed);
}

} // namespace eval
