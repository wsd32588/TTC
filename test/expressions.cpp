#include "arena.hpp"
#include "ast/expr.hpp"
#include "eval/evaluator.hpp"
#include "parser/parser.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

namespace {
using I = std::int64_t;

struct Case {
    std::string_view source;
    I value;
    EvalError error = {};
};

constexpr Case cases[] = {
    {"2 + 3 * 4", 14},
    {"8 - 3 - 2", 3},
    {"-(2 + 3)", -5},
    {"+5", 5},
    {"!0", 1},
    {"7 % 3", 1},
    {"-7 % 3", -1},
    {"7 % -3", 1},
    {"-7 % -3", -1},
    {"1 + 7 % 3", 2},
    {"10 + 7 % 3", 11},
    {"10 % 4 * 2", 4},
    {"20 % 6 / 2", 1},
    {"20 % 6 % 3", 2},
    {"1 + (7 % 3)", 2},
    {"~0", -1},
    {"~5", -6},
    {"~-1", 0},
    {"~~42", 42},
    {"~9223372036854775807", INT64_MIN},
    {"~(-9223372036854775807 - 1)", INT64_MAX},
    {"7 % 0", 0, EvalError::DivisionByZero},
    {"1 + 2 / (3 - 3)", 0, EvalError::DivisionByZero},
    // 左子树失败时，右子树仍在工作栈中。下次求值不能执行它。
    {"(1 / 0) + 2", 0, EvalError::DivisionByZero},
    {"1", 1},
    {"9223372036854775807 + 1", 0, EvalError::Overflow},
    {"-(-9223372036854775807 - 1)", 0, EvalError::Overflow},
    {"(-9223372036854775807 - 1) / -1", 0, EvalError::Overflow},
    {"(-9223372036854775807 - 1) % -1", 0, EvalError::Overflow},
};

bool matches(const Case& test, std::string_view name, CodeResult<I> result) {
    if (test.error == EvalError{} ? (result && result.value() == test.value)
                                  : (!result && result.error() == make_error_code(test.error))) {
        return true;
    }
    std::cerr << name << " failed for " << test.source << ", got ";
    if (result) std::cerr << result.value();
    else std::cerr << result.error();
    std::cerr << '\n';
    return false;
}

bool check_tree(const Case& test, const Expr* root, eval::EvalContext& ctx) {
    const bool recursive = matches(test, "eval_expr", eval::eval_expr(root));
    const bool iterative = matches(test, "stack_eval", eval::stack_eval(root, ctx));
    if (!ctx.work.empty() || !ctx.values.empty()) {
        std::cerr << "Evaluation left stack entries after " << test.source << '\n';
        return false;
    }
    return recursive && iterative;
}

bool run(const Case& test, eval::EvalContext& ctx) {
    FileTable files;
    files.add("expr.c", std::string(test.source));
    Parser parser(files);
    if (!parser.open_main_file("expr.c")) return false;
    const Expr* root = parser.expr();
    if (!root || parser.current_token_.kind != TokenKind::End) {
        std::cerr << "Incomplete parse: " << test.source << '\n';
        return false;
    }
    return check_tree(test, root, ctx);
}

// 构造左深树，单独验证显式栈扩容，避免递归求值耗尽调用栈。
bool deep_tree(eval::EvalContext& ctx) {
    Arena arena;
    const Expr literal{.integer_value = 1, .kind = ExprKind::Integer};
    Expr* root = arena.make<Expr>(literal);
    constexpr int depth = 16384;
    for (int i = 0; i < depth; ++i) {
        root = arena.make<Expr>(Expr{
            .lhs = root,
            .rhs = arena.make<Expr>(literal),
            .kind = ExprKind::Binary,
            .op = TokenKind::Plus,
        });
    }
    return matches({"deep addition", depth + 1}, "stack_eval", eval::stack_eval(root, ctx));
}
} // namespace

int main() {
    eval::EvalContext ctx;
    int failures = 0;
    for (const Case& test : cases) {
        if (!run(test, ctx)) ++failures;
    }
    if (!check_tree({"null node", 0, EvalError::NullNode}, nullptr, ctx)) ++failures;
    Expr one{.integer_value = 1, .kind = ExprKind::Integer};
    const Expr invalid{.rhs = &one, .kind = ExprKind::Unary, .op = TokenKind::Star};
    if (!check_tree({"invalid unary", 0, EvalError::InvalidOperator}, &invalid, ctx)) ++failures;
    if (!deep_tree(ctx)) ++failures;
    const auto work_capacity = ctx.work.capacity();
    const auto values_capacity = ctx.values.capacity();
    if (!run({"3 * 4", 12}, ctx)) ++failures;
    if (ctx.work.capacity() != work_capacity || ctx.values.capacity() != values_capacity) {
        std::cerr << "Stack storage was not reused after deep evaluation\n";
        ++failures;
    }
    std::cout << std::size(cases) << " expressions, invalid ASTs and context reuse, "
              << failures << " failures\n";
    return failures != 0;
}
