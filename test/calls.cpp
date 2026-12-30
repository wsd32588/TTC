#include "eval/evaluator.hpp"
#include "parser/parser.hpp"
#include "parser/parser_error.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace {
constexpr char definitions[] =
    "int add(int a, int b) { return a+b; } "
    "int tick(int x) { return x+1; } "
    "int zero(void) { return 0; } "
    "void noop(void) {} ";

bool nested_calls() {
    FileTable files;
    files.add("calls.c", std::string(definitions) + "add(tick(2), add(zero(), tick(3)));");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("calls.c")) return false;
    for (int i = 0; i < 4; ++i) {
        if (!parser.function_definition()) return false;
    }

    const auto result = parser.expr();
    if (!result || parser.current_token().kind != TokenKind::Semicolon) return false;
    const auto root = result.value();
    auto& table = unit.expressions;
    const auto* node = table.get(root);
    if (!node || node->kind != ExprKind::Call || node->first.valid() ||
        node->call.callee != unit.functions.find(unit.namespaces.global(), "add") ||
        table.type_of(root) != ast::int_type) return false;

    const auto args = table.arguments(root);
    if (args.size() != 2 || table.arguments(args[0]).size() != 1 ||
        table.arguments(args[1]).size() != 2) return false;
    auto dump = [&](DumpFormat format, std::string_view expected) {
        std::ostringstream out;
        return parser.dump_expr(root, format, out) && out.view() == expected;
    };
    if (!dump(DumpFormat::SExpr, "(add (tick 2) (add (zero) (tick 3)))") ||
        !dump(DumpFormat::Postfix, "PostOrder: \n2 tick zero 3 tick add add ")) return false;

    // 运行时调用不能被常量求值，也不能被原地替换成整数。
    eval::EvalContext ctx;
    if (eval::eval_expr(table, root) || eval::stack_eval(table, root, ctx) ||
        table.replace_with_integer(root, 0)) return false;
    const auto folded = eval::fold_expr(table, root, ctx);
    return folded && !folded.value() && table.get(root)->kind == ExprKind::Call;
}

bool overloaded_name() {
    FileTable files;
    files.add("calls.cpp", "int f(int x){return x;} int f(){return 1;} int g(){return f();}");
    TranslationUnit unit;
    unit.language = Language::CXX;
    Parser parser(files, unit);
    if (!parser.open_main_file("calls.cpp")) return false;
    const auto result = parser.translation_unit();
    return !result && result.error() == ParserError::OverloadUnsupported;
}

bool check_body(const char* body, std::error_code expected = {}) {
    FileTable files;
    files.add("body.c", std::string(definitions) + "int main(void) {" + body + "}");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("body.c")) return false;
    const auto result = parser.translation_unit();
    if (result ? !expected && parser.current_token().kind == TokenKind::End
               : result.error() == expected) return true;
    std::cerr << body << " -> " << (result ? "accepted" : result.error().message()) << '\n';
    return false;
}
} // namespace

int main() {
    if (!nested_calls()) {
        std::cerr << "Incorrect nested call bindings, argument ranges or traversal\n";
        return 1;
    }
    if (!overloaded_name()) {
        std::cerr << "Overload candidates must not silently bind by declaration order\n";
        return 1;
    }
    using E = ParserError;
    bool ok = check_body("int x=0; noop(); return 9 + add(x=1, tick(3));");
    ok &= check_body("return add(2,3);");
    ok &= check_body("return zero();");
    ok &= check_body("return add(2,tick(3));");
    ok &= check_body("return add(tick(1),tick(2));");
    ok &= check_body("return add(2,add(3,4));");
    ok &= check_body("return add();", E::ArgumentCountMismatch);
    ok &= check_body("return add(1);", E::ArgumentCountMismatch);
    ok &= check_body("return add(1,2,3);", E::ArgumentCountMismatch);
    ok &= check_body("return add(1,tick(2,3));", E::ArgumentCountMismatch);
    ok &= check_body("return add(noop(),2);", E::VoidValue);
    ok &= check_body("return noop();", E::VoidValue);
    ok &= check_body("if (noop()) return 1;", E::VoidValue);
    ok &= check_body("int x = noop();", E::VoidValue);
    ok &= check_body("int x = 0; x = noop();", E::VoidValue);
    ok &= check_body("return missing(1);", E::UndeclaredIdentifier);
    ok &= check_body("int add = 0; return add(1,2);", E::NotCallable);
    ok &= check_body("return add(1,);", E::ExpectedExpression);
    ok &= check_body("return add(1,2;", E::ExpectedRParen);
    return ok ? 0 : 1;
}
