#include "ast/order.hpp"
#include "eval/evaluator.hpp"

#include <iostream>
#include <type_traits>

namespace {
static_assert(!std::is_convertible_v<ast::Id<struct OtherTag>, ExprId>);
static_assert(sizeof(ExprId) == 4);
static_assert(sizeof(Expr) == 16);
static_assert(sizeof(eval::EvalFrame) == 8);

bool ids_and_visitors() {
    ExprTable table;
    const ExprId zero = table.integer(0, ast::int_type);
    const ExprId bad{1};
    if (zero.index != 0 || table.get({}) || table.get(bad) ||
        table.type_of({}).valid() || table.type_of(bad).valid() ||
        table.unary(TokenKind::Minus, bad, ast::int_type).valid() ||
        table.binary(TokenKind::Plus, bad, zero, ast::int_type).valid() ||
        table.replace_with_integer(bad, 1) || table.size() != 1) return false;

    const ExprId one = table.integer(1, ast::int_type);
    const ExprId sum = table.binary(TokenKind::Plus, zero, one, ast::int_type);
    // 相同的值可以有不同的类型，扩容后仍应按各自的 ExprId 取回。
    const ExprId long_zero = table.integer(0, ast::long_type);
    for (IntegerValue i = 0; i < 4096; ++i) {
        if (!table.integer(i, ast::int_type).valid()) return false;
    }
    if (table.type_of(zero) != ast::int_type || table.type_of(long_zero) != ast::long_type)
        return false;
    auto result = eval::eval_expr(table, sum);
    if (!result || result.value() != 1 || table.get(sum)->first != zero) return false;

    int visits = 0;
    auto status = traverse_ast<TraversalOrder::PostOrder>(table, sum,
        [&](const Expr&) -> CodeResult<void> {
            ++visits;
            return make_error_code(EvalError::InvalidOperator);
        });
    return !status && status.error() == EvalError::InvalidOperator && visits == 1;
}

bool partial_fold() {
    ExprTable table;
    const ExprId one = table.integer(1, ast::int_type);
    const ExprId a = table.integer(3, ast::int_type);
    const ExprId b = table.integer(3, ast::int_type);
    const ExprId diff = table.binary(TokenKind::Minus, a, b, ast::int_type);
    const ExprId root = table.binary(TokenKind::Slash, one, diff, ast::int_type);
    if (table.replace_with_integer(root, 42)) return false;
    eval::EvalContext ctx;
    ctx.mode = eval::EvalMode::Opportunistic;

    // 1 / (3 - 3) → 1 / 0。子树发生了折叠，但除法仍须保留。
    auto changed = eval::fold_expr(table, root, ctx);
    if (!changed || !changed.value() || table.get(root)->kind != ExprKind::Binary ||
        table.get(diff)->kind != ExprKind::Integer || table.get(diff)->integer_value != 0) return false;
    auto again = eval::fold_expr(table, root, ctx);
    if (!again || again.value()) return false;
    const ExprId invalid = table.unary(TokenKind::Star, one, ast::int_type);
    auto op_error = eval::fold_expr(table, invalid, ctx);
    if (op_error || op_error.error() != EvalError::InvalidOperator) return false;
    ctx.mode = eval::EvalMode::Required;
    auto strict = eval::fold_expr(table, root, ctx);
    return !strict && strict.error() == EvalError::DivisionByZero;
}

bool sparse_and_shared() {
    ExprTable table;
    eval::EvalContext ctx;
    const ExprId lhs = table.integer(8, ast::int_type);
    // 插入一棵独立的错误表达式，检查按边遍历不会触碰它。
    const ExprId one = table.integer(1, ast::int_type);
    const ExprId zero = table.integer(0, ast::int_type);
    const ExprId unrelated = table.binary(TokenKind::Slash, one, zero, ast::int_type);
    const ExprId rhs = table.integer(3, ast::int_type);
    const ExprId diff = table.binary(TokenKind::Minus, lhs, rhs, ast::int_type);
    const ExprId sum = table.binary(TokenKind::Plus, diff, diff, ast::int_type);
    if (table.get(diff)->first.valid() || table.get(sum)->first.valid()) return false;

    const ExprId bad = table.binary(TokenKind::Plus, unrelated, sum, ast::int_type);
    auto failure = eval::fold_expr(table, bad, ctx);
    if (failure || failure.error() != EvalError::DivisionByZero ||
        !ctx.work.empty() || !ctx.values.empty()) return false;
    auto result = eval::stack_eval(table, sum, ctx);
    if (!result || result.value() != 10) return false;
    auto folded = eval::fold_expr(table, sum, ctx);
    return folded && folded.value() && table.get(sum)->kind == ExprKind::Integer &&
           table.get(sum)->integer_value == 10 && table.get(diff)->kind == ExprKind::Integer &&
           table.get(diff)->integer_value == 5 && table.get(unrelated)->kind == ExprKind::Binary;
}
} // namespace

int main() {
    std::cout << "ExprId=" << sizeof(ExprId) << " Expr=" << sizeof(Expr)
              << " EvalFrame=" << sizeof(eval::EvalFrame) << '\n';
    if (!ids_and_visitors()) {
        std::cerr << "ID validation, reallocation or visitor error propagation failed\n";
        return 1;
    }
    if (!partial_fold()) {
        std::cerr << "Partial folding failed\n";
        return 1;
    }
    if (!sparse_and_shared()) {
        std::cerr << "Sparse or shared tree evaluation failed\n";
        return 1;
    }
}
