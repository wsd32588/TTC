#include "eval/evaluator.hpp"
#include "parser/parser.hpp"
#include "parser/parser_error.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
bool main_definition() {
    FileTable files;
    files.add("main.c", "int main(void) { return 2 + 3 * 4; }");
    Parser parser(files);
    if (!parser.open_main_file("main.c")) return false;

    const auto id = parser.function_definition();
    if (!id || parser.current_token().kind != TokenKind::End) return false;

    // FuncDeclId -> 函数体 -> return 语句 -> 表达式
    const auto& functions = parser.functions();
    const FunctionDecl* fn = functions.get(id.value());
    if (!fn || fn->name != "main" || fn->return_type != ast::int_type ||
        !functions.params(id.value()).empty()) return false;

    const auto& statements = parser.statement();
    const auto children = statements.children(fn->body);
    if (children.size() != 1) return false;
    const Stmt* ret = statements.get(children.front());
    if (!ret || ret->kind != StmtKind::Return) return false;

    std::ostringstream out;
    if (!parser.dump_expr(ret->expr, DumpFormat::SExpr, out) ||
        out.str() != "(+ 2 (* 3 4))") return false;
    const auto result = eval::eval_expr(parser.expressions(), ret->expr);
    return result && result.value() == 14;
}

bool multiple_definitions() {
    FileTable files;
    files.add("params.c", "int first(int x, int y) { return 1; } "
                          "int empty() {} "
                          "int last(int z) { return 3; }");
    Parser parser(files);
    if (!parser.open_main_file("params.c")) return false;
    const auto first = parser.function_definition();
    if (!first || parser.current_token().kind != TokenKind::KwInt) return false;
    const auto empty = parser.function_definition();
    if (!empty || parser.current_token().kind != TokenKind::KwInt) return false;
    const auto last = parser.function_definition();
    if (!last || parser.current_token().kind != TokenKind::End) return false;

    const auto& table = parser.functions();
    const auto functions = table.top_level();
    if (functions.size() != 3 || functions[0].name != "first" ||
        functions[1].name != "empty" || functions[2].name != "last") return false;

    const auto xy = table.params(first.value());
    const auto z = table.params(last.value());
    return xy.size() == 2 && xy[0].name == "x" && xy[1].name == "y" &&
           xy[0].type == ast::int_type && xy[1].type == ast::int_type &&
           table.params(empty.value()).empty() && z.size() == 1 && z[0].name == "z" &&
           !table.get({}) && !table.get(FuncDeclId{3}) && table.params({}).empty();
}

bool rejected(std::string_view source, ParserError error, TokenKind stopped_at) {
    FileTable files;
    files.add("bad.c", std::string(source));
    Parser parser(files);
    if (!parser.open_main_file("bad.c")) return false;
    const auto result = parser.function_definition();
    if (result || result.error() != error || parser.current_token().kind != stopped_at ||
        !parser.functions().top_level().empty()) return false;
    // 缺分号的用例都只有一条不完整的语句，不能把它加入语句表。
    return error != ParserError::ExpectedSemicolon || !parser.statement().get(StmtId{0});
}
} // namespace

int main() {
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
        {"f(void) {}", E::ExpectedInt, K::Identifier},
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
    };
    for (const auto& test : cases) {
        if (!rejected(test.source, test.error, test.stopped_at)) {
            std::cerr << "Unexpected parser state for " << test.source << '\n';
            return 1;
        }
    }
    return 0;
}
