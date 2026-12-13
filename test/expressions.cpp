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

bool run(const Case& test) {
    FileTable files;
    files.add("expr.c", std::string(test.source));
    Parser parser(files);
    if (!parser.open_main_file("expr.c")) return false;
    const Expr* root = parser.expr();
    if (!root || parser.current_token_.kind != TokenKind::End) {
        std::cerr << "Incomplete parse: " << test.source << '\n';
        return false;
    }
    const bool recursive = matches(test, "eval_expr", eval_expr(root));
    const bool iterative = matches(test, "stack_eval", parser.stack_eval(root));
    return recursive && iterative;
}

// 构造左深树，单独验证显式栈扩容，避免递归求值耗尽调用栈。
bool deep_tree() {
    FileTable files;
    Parser parser(files);
    Arena arena;
    Expr* root = arena.make<Expr>(Expr{ExprKind::Integer, 1});
    constexpr int depth = 16384;
    for (int i = 0; i < depth; ++i) {
        Expr* one = arena.make<Expr>(Expr{ExprKind::Integer, 1});
        root = arena.make<Expr>(Expr{ExprKind::Binary, 0, TokenKind::Plus, root, one});
    }
    return matches({"deep addition", depth + 1}, "stack_eval", parser.stack_eval(root));
}
} // namespace

int main() {
    int failures = 0;
    for (const Case& test : cases) {
        if (!run(test)) ++failures;
    }
    if (!deep_tree()) ++failures;
    std::cout << std::size(cases) << " expressions, 1 deep tree, " << failures << " failures\n";
    return failures != 0;
}
