#include "eval/eval_error.hpp"
#include "ir/ir_builder.hpp"
#include "ir/dump.hpp"
#include "ir/function.hpp"
#include "parser/parser.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
bool check_expression(std::string_view source, Operand expected, std::string_view expected_ir) {
    FileTable files;
    files.add("expr.c", std::string(source));
    TranslationUnit unit;
    ExprId root;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("expr.c")) return false;
        const auto parsed = parser.expr();
        if (!parsed || parser.current_token().kind != TokenKind::End) {
            std::cerr << "Incomplete parse of " << source << '\n';
            return false;
        }
        root = parsed.value();
    }

    // Parser 已销毁。直接用 AST 生成表达式的 IR，不手动追加指令。
    IRFunction fn;
    IRBuilder builder(unit);
    const auto lowered = builder.lower_expr(root, fn);
    if (!lowered) {
        std::cerr << source << ": " << lowered.error().message() << '\n';
        return false;
    }
    const Operand& value = lowered.value();
    std::ostringstream out;
    dump_ir(fn, out);
    const bool matches = value.kind == expected.kind &&
        (expected.kind == OperandKind::Immediate ? value.imm == expected.imm
                                                 : value.result == expected.result);
    if (matches && out.view() == expected_ir) return true;

    std::cerr << "Failed to lower " << source << "\nExpected IR:\n" << expected_ir
              << "Actual IR:\n" << out.view();
    if (!matches) std::cerr << "Wrong expression result operand\n";
    return false;
}

bool check_function(std::string_view source, TypeId return_type, std::string_view expected_ir) {
    FileTable files;
    files.add("fn.c", std::string(source));
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("fn.c")) return false;
    const auto id = parser.function_definition();
    if (!id || parser.current_token().kind != TokenKind::End) {
        std::cerr << "Incomplete parse of " << source << '\n';
        return false;
    }
    const auto* decl = unit.functions.get(id.value());
    if (!decl || decl->return_type != return_type || unit.functions.top_level().size() != 1) {
        std::cerr << "Incorrect function declaration for " << source << '\n';
        return false;
    }

    IRBuilder builder(unit);
    const auto fn = builder.lower_function(*decl);
    if (!fn) {
        std::cerr << source << ": " << fn.error().message() << '\n';
        return false;
    }
    std::ostringstream out;
    dump_ir(fn.value(), out);
    if (out.view() == expected_ir) return true;
    std::cerr << source << "\nExpected IR:\n" << expected_ir << "Actual IR:\n" << out.view();
    return false;
}

bool check_integer_types() {
    FileTable files;
    files.add("types.c", "((1 - 3) / 2u + 4LL) * 5ULL");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("types.c")) return false;
    const auto root = parser.expr();
    if (!root || parser.current_token().kind != TokenKind::End) return false;

    IRFunction fn;
    IRBuilder builder(unit);
    if (!builder.lower_expr(root.value(), fn)) return false;
    // 同一棵树内逐级转换，每条指令都要保留自己的类型。
    const auto insts = fn.instructions();
    return insts.size() == 4 && insts[0].int_type == IRIntType::I32 &&
           insts[1].int_type == IRIntType::U32 && insts[2].int_type == IRIntType::I64 &&
           insts[3].int_type == IRIntType::U64;
}

bool check_failures() {
    TranslationUnit unit;
    IRFunction fn;
    IRBuilder builder(unit);
    if (builder.lower_expr(ExprId{}, fn) || !fn.instructions().empty()) return false;

    // 故意构造没有对应 IR 的运算。左侧追加失败后，右侧合法的加法也不应执行。
    auto& table = unit.expressions;
    const auto one = table.integer(1, ast::int_type);
    const auto invalid = table.unary(TokenKind::Star, one, ast::int_type);
    const auto two = table.integer(2, ast::int_type);
    const auto three = table.integer(3, ast::int_type);
    const auto sum = table.binary(TokenKind::Plus, two, three, ast::int_type);
    const auto root = table.binary(TokenKind::Plus, invalid, sum, ast::int_type);
    const auto bad_binary = table.binary(TokenKind::Bang, two, three, ast::int_type);
    if (!root.valid() || !bad_binary.valid()) return false;
    const StmtId children[] = {unit.statements.return_stmt(invalid)};
    const FunctionDecl bad{"main", ast::int_type, 0, 0, unit.statements.compound(children), unit.namespaces.global()};
    if (builder.lower_function(bad)) return false;

    // 选择性折叠只允许算术异常回退。遇到非法运算符仍应保留求值器的错误。
    IRBuilder opportunistic(unit, eval::EvalMode::Opportunistic);
    const auto unary_error = opportunistic.lower_expr(invalid, fn);
    const auto binary_error = opportunistic.lower_expr(bad_binary, fn);
    if (unary_error || unary_error.error() != EvalError::InvalidOperator ||
        binary_error || binary_error.error() != EvalError::InvalidOperator) return false;

    const auto unary = builder.lower_expr(root, fn);
    const auto binary = builder.lower_expr(bad_binary, fn);
    return !unary && unary.error() == std::errc::not_supported &&
           unary.error().message() == "Star ('*') is not supported" &&
           !binary && binary.error() == std::errc::not_supported &&
           binary.error().message() == "Bang ('!') is not supported" &&
           fn.instructions().empty();
}
} // namespace

int main() {
    int failures = 0;
    if (!check_expression("2 + 3 * 4", result_of(InstId{1}),
                          "%0 = mul 3, 4\n%1 = add 2, %0\n")) ++failures;
    if (!check_expression("-(2 + 3)", result_of(InstId{1}),
                          "%0 = add 2, 3\n%1 = neg %0\n")) ++failures;
    if (!check_expression("8 - 3 - 2", result_of(InstId{1}),
                          "%0 = sub 8, 3\n%1 = sub %0, 2\n")) ++failures;
    if (!check_expression("+5", immediate(5), "")) ++failures;
    if (!check_expression("+(2 + 3)", result_of(InstId{0}), "%0 = add 2, 3\n")) ++failures;
    if (!check_function("void f(void) {}", ast::void_type, "ret_void\n")) ++failures;
    if (!check_function("void f(int x) { 1 + 2; { return; } 3 * 4; }",
                        ast::void_type, "%0 = add 1, 2\nret_void\n")) ++failures;
    if (!check_function("int f(void) {}", ast::int_type, "ret_void\n")) ++failures;
    if (!check_function("int main(void) {}", ast::int_type, "ret 0\n")) ++failures;
    if (!check_function("int main(void) { { return 7; } return 5; }",
                        ast::int_type, "ret 7\n")) ++failures;
    if (!check_integer_types()) {
        std::cerr << "Wrong IR integer types after arithmetic conversions\n";
        ++failures;
    }
    if (!check_failures()) {
        std::cerr << "Expected lowering to stop on invalid nodes or failed append\n";
        ++failures;
    }
    return failures != 0;
}
