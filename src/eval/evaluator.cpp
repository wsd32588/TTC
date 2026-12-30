#include "eval/evaluator.hpp"


#include "sema/type_view.hpp"
#include "ast/expr.hpp"
#include "eval/arithmetic.hpp"
#include "sema/operand_type.hpp"

namespace eval {


template<typename F>
CodeResult<IntegerValue> dispatch_integer(
    TypeId type,
    F&& fn
) noexcept {
    const auto view = types::reflect(type);

    if (!view.is_integer()) {
        return make_error_code(EvalError::InvalidExpression);
    }

    switch (view.size() * platform::bits_per_byte) {
    case 32:
        return view.is_signed() 
        ? fn.template operator()<std::int32_t>()
        : fn.template operator()<std::uint32_t>();
    case 64:
        return view.is_signed() 
        ? fn.template operator()<std::int64_t>()
        : fn.template operator()<std::uint64_t>();
    default:
        return make_error_code(EvalError::InvalidExpression);
    }
}

template<std::integral T>
CodeResult<T> eval_unary(
    TokenKind op,
    T rhs
) noexcept {
    switch (op) {
    case TokenKind::Plus:  return CodeResult<T>::Ok(rhs);
    case TokenKind::Minus: return neg(rhs);
    case TokenKind::Bang:  return CodeResult<T>::Ok(rhs == 0);
    case TokenKind::Tilde: return CodeResult<T>::Ok(~rhs);
    default: return make_error_code(EvalError::InvalidOperator);
    }
}

template<std::integral T>
CodeResult<T> eval_binary(
    TokenKind op,
    T lhs,
    T rhs
) noexcept {
    switch (op) {
    case TokenKind::Plus:
        if constexpr (std::is_unsigned_v<T>){
            return CodeResult<T>::Ok(static_cast<T>(lhs + rhs));
        } else {
            return add(lhs, rhs);
        }
    case TokenKind::Minus:
        if constexpr (std::is_unsigned_v<T>){
            return CodeResult<T>::Ok(static_cast<T>(lhs - rhs));
        } else {
            return sub(lhs, rhs);
        }
    case TokenKind::Star:
        if constexpr (std::is_unsigned_v<T>){
            return CodeResult<T>::Ok(static_cast<T>(lhs * rhs));
        } else {
            return mul(lhs, rhs);
        }
    case TokenKind::Slash:  return div(lhs, rhs);
    case TokenKind::Modulo: return mod(lhs, rhs);
    case TokenKind::Equal: return CodeResult<T>::Ok(static_cast<T>(lhs == rhs));
    case TokenKind::Less: return CodeResult<T>::Ok(static_cast<T>(lhs < rhs));
    case TokenKind::Greater: return CodeResult<T>::Ok(static_cast<T>(lhs > rhs));
    case TokenKind::LessEqual: return CodeResult<T>::Ok(static_cast<T>(lhs <= rhs));
    case TokenKind::GreaterEqual: return CodeResult<T>::Ok(static_cast<T>(lhs >= rhs));
    case TokenKind::NotEqual: return CodeResult<T>::Ok(static_cast<T>(lhs != rhs));
    case TokenKind::LogicalAnd: return CodeResult<T>::Ok(static_cast<T>(lhs && rhs));
    case TokenKind::LogicalOr: return CodeResult<T>::Ok(static_cast<T>(lhs || rhs));
    default: return make_error_code(EvalError::InvalidOperator);
    }
}

CodeResult<IntegerValue> eval_binary(
    TypeId type,
    TokenKind op,
    IntegerValue lhs,
    IntegerValue rhs
) noexcept {
    const auto result = dispatch_integer(
            type,
            [&]<typename T>() -> CodeResult<IntegerValue> {
                const T value = TRY(eval_binary<T>(
                    op,
                    static_cast<T>(lhs),
                    static_cast<T>(rhs)
                ));

                return CodeResult<IntegerValue>::Ok(
                    static_cast<IntegerValue>(value)
                );
            }
        );
        if (!result) return result.error();

    return CodeResult<IntegerValue>::Ok(
        static_cast<IntegerValue>(result.value())
    );
}

CodeResult<IntegerValue> eval_unary(
    TypeId type,
    TokenKind op,
    IntegerValue rhs
) noexcept {
    if (op == TokenKind::Bang) {
        return CodeResult<IntegerValue>::Ok(rhs == 0);
    }
    const auto result = dispatch_integer(
            type,
            [&]<typename T>() -> CodeResult<IntegerValue> {
                const T value = TRY(eval_unary<T>(
                    op,
                    static_cast<T>(rhs)
                ));

                return CodeResult<IntegerValue>::Ok(
                    static_cast<IntegerValue>(value)
                );
            }
        );
        if (!result) return result.error();

    return CodeResult<IntegerValue>::Ok(
        static_cast<IntegerValue>(result.value())
    );
}

namespace {
// 每次只归约一个节点。无法折叠的子树仍由原编号引用。
CodeResult<bool> try_fold_node(ExprTable& table, ExprId id, EvalMode mode) noexcept {
    const Expr* node = table.get(id);
    if (!node) return make_error_code(EvalError::NullNode);
    switch (node->kind) {
    case ExprKind::Integer:
    case ExprKind::DeclRef:
    case ExprKind::Call:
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

    const TypeId type = sema::operand_type(table, *node);

    const auto value = lhs
        ? eval_binary(type, node->op, lhs->integer_value, rhs->integer_value)
        : eval_unary(type, node->op, rhs->integer_value);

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
CodeResult<void> run_stack(
    const ExprTable& table,
    ExprId root,
    EvalContext& ctx,
    auto&& after_lhs,
    auto&& finish
) noexcept {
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
            case ExprKind::DeclRef:
            case ExprKind::Call: // 调用可能有副作用，常量折叠保留整次调用。
                break;
            case ExprKind::Unary:
                frame.step = EvalStep::AfterRhs;
                ctx.work.push_back({node->children.rhs, frame.reach});
                continue;
            case ExprKind::Binary:
                frame.step = EvalStep::AfterLhs;
                ctx.work.push_back({node->children.lhs, frame.reach});
                continue;
            default:
                return make_error_code(EvalError::InvalidExpression);
            }
            break;
        case EvalStep::AfterLhs:{
                const EvalReach rhs_reach = after_lhs(frame, *node);
                if (rhs_reach == EvalReach::Never) {
                    ctx.work.pop_back();
                    continue;
                }

                frame.step = EvalStep::AfterRhs;
                ctx.work.push_back({node->children.rhs, rhs_reach});
                continue;
            }
        case EvalStep::AfterRhs:
            break;
        }
        const EvalFrame done = frame;
        ctx.work.pop_back();
        TRY_VOID(finish(done, *node));
    }
    return CodeResult<void>::Ok();
}
} // namespace

CodeResult<IntegerValue> eval_expr(const ExprTable& table, ExprId root) noexcept {
    const Expr* node = table.get(root);
    if (!node) return make_error_code(EvalError::NullNode);
    const TypeId type = sema::operand_type(table, *node);

    switch (node->kind) {
    case ExprKind::Integer:
        return CodeResult<IntegerValue>::Ok(
        static_cast<IntegerValue>(node->integer_value)
        );
    case ExprKind::Unary: {
        const IntegerValue rhs = TRY(eval_expr(table, node->children.rhs));
        return eval_unary(type,node->op, rhs);
    }
    case ExprKind::Binary: {
        const auto lhs = TRY(eval_expr(table, node->children.lhs));
        if (should_short_circuit(node->op, lhs)) {
            return CodeResult<IntegerValue>::Ok((lhs != 0));
        }
        const auto rhs = TRY(eval_expr(table, node->children.rhs));

        return eval_binary(type, node->op, lhs, rhs);
    }
    case ExprKind::DeclRef:
    case ExprKind::Call:
        break;
    }
    return make_error_code(EvalError::InvalidExpression);
}

CodeResult<IntegerValue> stack_eval(const ExprTable& table, ExprId root, EvalContext& ctx) noexcept {
    auto finish = [&](EvalFrame, const Expr& node) -> CodeResult<void> {
        if (node.kind == ExprKind::DeclRef || node.kind == ExprKind::Call) {
            return make_error_code(EvalError::InvalidExpression);
        }
        const TypeId type = sema::operand_type(table, node);
        if (node.kind == ExprKind::Integer) {
            ctx.values.push_back(node.integer_value);
        } else if (node.kind == ExprKind::Unary) {
            ctx.values.back() = TRY(eval_unary(type, node.op, ctx.values.back()));
        } else {
            const IntegerValue rhs = ctx.values.back();
            ctx.values.pop_back();
            ctx.values.back() = TRY(eval_binary(type, node.op, ctx.values.back(), rhs));
        }
        return CodeResult<void>::Ok();
    };

    auto after_lhs = [&](EvalFrame frame, const Expr& node) -> EvalReach {
        const auto lhs = ctx.values.back();

       if (should_short_circuit(node.op, lhs)) {
            ctx.values.back() = lhs != 0;
            return EvalReach::Never;
        }
        return frame.reach;
    };

    auto status = run_stack(table, root, ctx, after_lhs, finish);
    auto result = status ? CodeResult<IntegerValue>::Ok(ctx.values.back())
                         : CodeResult<IntegerValue>::Err(status.error());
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
        auto finish = [&](EvalFrame frame, const Expr&) -> CodeResult<void> {
            const auto mode = frame.reach == EvalReach::Conditional
                ? EvalMode::Opportunistic
                : ctx.mode;
            changed |= TRY(try_fold_node(table, frame.node, mode));
            return CodeResult<void>::Ok();
        };
        auto after_lhs = [&](EvalFrame frame, const Expr& expr) -> EvalReach {
            if (expr.op != TokenKind::LogicalAnd &&
                expr.op != TokenKind::LogicalOr) {
                return frame.reach;
            }

            if (table.try_fold_short_circuit(frame.node)) {
                changed = true;
                return EvalReach::Never;
            }
            const Expr* lhs = table.get(expr.children.lhs);
            
            return lhs->kind == ExprKind::Integer
                ? frame.reach
                : EvalReach::Conditional;
        };
        auto status = run_stack(table, root, ctx, after_lhs, finish);
        ctx.clear();
        if (!status) return status.error();
    }
    return CodeResult<bool>::Ok(changed);
}

} // namespace eval
