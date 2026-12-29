#include "eval/evaluator.hpp"
#include "parser/parser.hpp"
#include "parser/parser_error.hpp"
#include "units/translation.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
bool main_definition() {
    FileTable files;
    files.add("main.c", "int main(void) { return 2 + 3 * 4; }");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("main.c")) return false;

    const auto id = parser.function_definition();
    if (!id || parser.current_token().kind != TokenKind::End) return false;

    // FuncDeclId -> 函数体 -> return 语句 -> 表达式
    const auto& functions = unit.functions;
    const FunctionDecl* fn = functions.get(id.value());
    if (!fn || fn->name != "main" || fn->return_type != ast::int_type ||
        !functions.params(id.value()).empty()) return false;

    const auto& statements = unit.statements;
    const auto children = statements.children(fn->body);
    if (children.size() != 1) return false;
    const Stmt* ret = statements.get(children.front());
    if (!ret || ret->kind != StmtKind::Return) return false;

    std::ostringstream out;
    if (!parser.dump_expr(ret->expr, DumpFormat::SExpr, out) ||
        out.str() != "(+ 2 (* 3 4))") return false;
    const auto result = eval::eval_expr(unit.expressions, ret->expr);
    return result && result.value() == 14;
}

bool multiple_definitions() {
    FileTable files;
    files.add("params.c", "int first(int x, int y) { return 1; } "
                          "int empty() {} "
                          "int last(int z) { return 3; }");
    TranslationUnit unit;
    FuncDeclId first, empty, last;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("params.c")) return false;
        auto parse = [&](FuncDeclId& id, TokenKind next) {
            const auto fn = parser.function_definition();
            if (!fn || parser.current_token().kind != next) return false;
            id = fn.value();
            return true;
        };
        if (!parse(first, TokenKind::KwInt) || !parse(empty, TokenKind::KwInt) ||
            !parse(last, TokenKind::End)) return false;
    }

    // 保留 FileTable，验证 Parser 销毁后仍能按编号读取函数名和形参名。
    const auto& table = unit.functions;
    const auto functions = table.top_level();
    if (functions.size() != 3 || functions[0].name != "first" ||
        functions[1].name != "empty" || functions[2].name != "last") return false;
    
    const auto xy = table.params(first);
    const auto z = table.params(last);
    const auto xy_first = unit.variables.get(xy[0]);
    const auto xy_second = unit.variables.get(xy[1]);
    const auto z_first = unit.variables.get(z[0]);
    return xy.size() == 2 && xy_first->name == "x" && xy_second->name == "y" &&
           xy_first->type == ast::int_type && xy_second->type == ast::int_type &&
           table.params(empty).empty() && z.size() == 1 && z_first->name == "z" &&
           !table.get({}) && !table.get(FuncDeclId{3}) && table.params(FuncDeclId{}).empty();
}

bool record_members() {
    FileTable files;
    files.add("members.c", "enum Value { base = 2, next }; struct S { int x; };"
              "int f(void) {struct S a = {base}; struct S b = {next}; return a.x + b.x;}");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("members.c") || !parser.translation_unit() ||
        unit.functions.top_level().size() != 1) return false;
    const auto body = unit.statements.children(unit.functions.top_level()[0].body);
    if (body.size() != 3) return false;
    const auto* ret = unit.statements.get(body.back());
    if (!ret || ret->kind != StmtKind::Return) return false;
    std::ostringstream out;
    return parser.dump_expr(ret->expr, DumpFormat::SExpr, out) && out.view() == "(+ a.x b.x)";
}

bool rejected(std::string_view source, ParserError error, TokenKind stopped_at) {
    FileTable files;
    files.add("bad.c", std::string(source));
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("bad.c")) return false;
    const auto result = parser.function_definition();
    if (result || result.error() != error || parser.current_token().kind != stopped_at ||
        !unit.functions.top_level().empty()) return false;
    // 缺分号的用例都只有一条不完整的语句，不能把它加入语句表。
    return error != ParserError::ExpectedSemicolon || !unit.statements.get(StmtId{0});
}
} // namespace

int main() {
    if (!record_members()) {
        std::cerr << "Incorrect member binding or member spelling\n";
        return 1;
    }
    if (!main_definition()) {
        std::cerr << "Unexpected AST or value for int main(void)\n";
        return 1;
    }
    if (!multiple_definitions()) {
        std::cerr << "Incorrect function order, parameter ranges or token consumption\n";
        return 1;
    }
    using E = ParserError;
    using K = TokenKind;
    constexpr struct {
        std::string_view source;
        ParserError error;
        TokenKind stopped_at;
    } cases[] = {
        {"f(void) {}", E::ExpectedReturnType, K::Identifier},
        {"void main(void) {}", E::MainMustReturnInt, K::LParen},
        {"void f(void) { { return 1; } }", E::ReturnValueInVoid, K::Integer},
        {"void f(void) { return }", E::ExpectedSemicolon, K::RBrace},
        {"int f(void) { return; }", E::ExpectedExpression, K::Semicolon},
        {"int (void) {}", E::ExpectedIdentifier, K::LParen},
        {"int f {}", E::ExpectedLParen, K::LBrace},
        {"int f(int) {}", E::ExpectedIdentifier, K::RParen},
        {"int f(int x,) {}", E::ExpectedInt, K::RParen},
        {"int f(void, int x) {}", E::ExpectedRParen, K::Comma},
        {"int f(void {}", E::ExpectedRParen, K::LBrace},
        {"int f(void);", E::ExpectedLBrace, K::Semicolon},
        {"int f(void) { 1 + 2 }", E::ExpectedSemicolon, K::RBrace},
        {"int f(void) { return 1 }", E::ExpectedSemicolon, K::RBrace},
        {"int f(void) { return 1;", E::UnexpectedEnd, K::End},
        {"int f(void) { do {} (0); }", E::ExpectedWhile, K::LParen},
        {"int f(void) { do {} while (); }", E::ExpectedExpression, K::RParen},
        {"int f(void) { while (1) { break } }", E::ExpectedSemicolon, K::RBrace},
        {"int f(void) { do continue while (1); }", E::ExpectedSemicolon, K::KwWhile},
        {"int f(void) { break; }", E::BreakOutsideLoop, K::KwBreak},
        {"int f(void) { do {} while (0); continue; }", E::ContinueOutsideLoop, K::KwContinue},
        {"int f(void) { for ;;) {} }", E::ExpectedLParen, K::Semicolon},
        {"int f(void) { for (int i = 0) {} }", E::ExpectedSemicolon, K::RParen},
        {"int f(void) { for (int i = 0; i < 3; i = i + 1 {} }", E::ExpectedRParen, K::LBrace},
        {"int f(void) { for (int i = 0; i < 3; i = i + 1) {} return i; }", E::UndeclaredIdentifier, K::Identifier},
        {"int f(void) { for (;;) {} break; }", E::BreakOutsideLoop, K::KwBreak},
    };
    for (const auto& test : cases) {
        if (!rejected(test.source, test.error, test.stopped_at)) {
            std::cerr << "Unexpected parser state for " << test.source << '\n';
            return 1;
        }
    }
    return 0;
}
