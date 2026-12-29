#include "ast/expr.hpp"
#include "eval/evaluator.hpp"
#include "parser/parser.hpp"
#include "parser/parser_error.hpp"
#include "units/translation.hpp"

#include <cstdint>
#include <iostream>
#include <sstream>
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
    {"0 && 1 / 0", 0},
    {"1 || 1 / 0", 1},
    {"!(0 && 1 / 0)", 1},
    {"2 && 3", 1},
    {"0 || 2", 1},
    {"1 && 1 / 0", 0, EvalError::DivisionByZero},
    {"0 || 1 / 0", 0, EvalError::DivisionByZero},
};

bool matches(const Case& test, std::string_view name, CodeResult<IntegerValue> result) {
    if (test.error == EvalError{} ? (result && result.value() == static_cast<IntegerValue>(test.value))
                                  : (!result && result.error() == make_error_code(test.error))) {
        return true;
    }
    std::cerr << name << " failed for " << test.source << ", got ";
    if (result) std::cerr << result.value();
    else std::cerr << result.error();
    std::cerr << '\n';
    return false;
}

bool check_tree(const Case& test, ExprTable& table, ExprId root, eval::EvalContext& ctx) {
    const bool recursive = matches(test, "eval_expr", eval::eval_expr(table, root));
    const bool iterative = matches(test, "stack_eval", eval::stack_eval(table, root, ctx));
    if (!ctx.work.empty() || !ctx.values.empty()) {
        std::cerr << "Evaluation left stack entries after " << test.source << '\n';
        return false;
    }

    const Expr* node = table.get(root);
    const bool was_operator = node && node->kind != ExprKind::Integer;
    auto folded = eval::fold_expr(table, root, ctx);
    if (test.error != EvalError{}) {
        if (folded || folded.error() != make_error_code(test.error)) {
            std::cerr << "Wrong folding error for " << test.source << '\n';
            return false;
        }
    } else {
        auto again = eval::fold_expr(table, root, ctx);
        if (!folded || folded.value() != was_operator || !again || again.value() ||
            !node || node->kind != ExprKind::Integer || node->integer_value != static_cast<IntegerValue>(test.value)) {
            std::cerr << "Wrong fold or non-idempotent fold for " << test.source << '\n';
            return false;
        }
    }
    return recursive && iterative;
}

bool run(const Case& test, eval::EvalContext& ctx) {
    FileTable files;
    files.add("expr.c", std::string(test.source));
    TranslationUnit unit;
    ExprId root;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("expr.c")) return false;
        const auto parsed = parser.expr();
        if (!parsed || parser.current_token().kind != TokenKind::End) {
            std::cerr << "Incomplete parse: " << test.source << '\n';
            return false;
        }
        root = parsed.value();
    }
    // Parser 销毁后，原 ExprId 仍可用于求值和折叠。
    return check_tree(test, unit.expressions, root, ctx);
}

bool parser_checks(eval::EvalContext& ctx) {
    FileTable files;
    files.add("stmts.c", "return 2 + 3 * 4; return -(8 - 3 - 2);");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("stmts.c")) return false;
    auto first = parser.stmt();
    auto second = parser.stmt();
    if (!first || !second || parser.current_token().kind != TokenKind::End) return false;

    const auto& statements = unit.statements;
    const Stmt* first_stmt = statements.get(first.value());
    const Stmt* second_stmt = statements.get(second.value());
    if (!first_stmt || first_stmt->kind != StmtKind::Return ||
        !second_stmt || second_stmt->kind != StmtKind::Return) return false;
    const ExprId a = first_stmt->expr;
    const ExprId b = second_stmt->expr;
    auto& table = unit.expressions;
    if (a.index != 4 || table.get(a)->first.index != 0 || table.get(b)->first.index != 5) return false;
    auto dump = [&](ExprId id, DumpFormat format, std::string_view expected) {
        std::ostringstream out;
        return parser.dump_expr(id, format, out) && out.str() == expected;
    };
    if (!dump(a, DumpFormat::Prefix, "PreOrder: \n+ 2 * 3 4 ") ||
        !dump(a, DumpFormat::Infix, "InOrder: \n2 + 3 * 4 ") ||
        !dump(a, DumpFormat::Postfix, "PostOrder: \n2 3 4 * + ") ||
        !dump(a, DumpFormat::SExpr, "(+ 2 (* 3 4))") ||
        !dump(b, DumpFormat::SExpr, "(- (- (- 8 3) 2))")) return false;

    // 只折叠第二条语句，不应改变第一条语句的节点。
    auto result = eval::fold_expr(table, b, ctx);
    if (!result || !result.value() || !dump(b, DumpFormat::SExpr, "-3") ||
        !dump(a, DumpFormat::SExpr, "(+ 2 (* 3 4))")) return false;

    files.add("bad.c", "return 1 + ;");
    TranslationUnit bad_unit;
    Parser bad(files, bad_unit);
    if (!bad.open_main_file("bad.c")) return false;
    auto invalid = bad.stmt();
    return !invalid && invalid.error() == ParserError::ExpectedExpression &&
           bad.current_token().kind == TokenKind::Semicolon;
}

bool compound_checks() {
    FileTable files;
    files.add("blocks.c", "{} {1+2; {3*4; 5-6;} return 7;} 9;");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("blocks.c")) return false;
    const auto& table = unit.statements;
    const auto empty = parser.stmt();
    if (!empty || !table.get(empty.value()) || table.get(empty.value())->kind != StmtKind::Compound ||
        !table.children(empty.value()).empty() || parser.current_token().kind != TokenKind::LBrace) {
        return false;
    }

    const auto block = parser.stmt();
    if (!block || parser.current_token().text != "9") return false;
    const auto outer = table.children(block.value());
    if (outer.size() != 3) return false;
    const auto inner = table.children(outer[1]);
    auto matches_stmt = [&](StmtId id, StmtKind kind, std::string_view expected) {
        const Stmt* stmt = table.get(id);
        std::ostringstream out;
        return stmt && stmt->kind == kind && parser.dump_expr(stmt->expr, DumpFormat::SExpr, out)
               && out.str() == expected;
    };
    if (inner.size() != 2 || !matches_stmt(outer[0], StmtKind::Expression, "(+ 1 2)") ||
        !matches_stmt(inner[0], StmtKind::Expression, "(* 3 4)") ||
        !matches_stmt(inner[1], StmtKind::Expression, "(- 5 6)") ||
        !matches_stmt(outer[2], StmtKind::Return, "7")) return false;

    const auto last = parser.stmt();
    if (!last || !matches_stmt(last.value(), StmtKind::Expression, "9") ||
        parser.current_token().kind != TokenKind::End) return false;

    const StmtId invalid[] = {block.value(), StmtId{}};
    return !unit.statements.compound(invalid).valid();
}

bool statement_error(std::string_view source, ParserError error, TokenKind stopped_at) {
    FileTable files;
    files.add("error.c", std::string(source));
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("error.c")) return false;
    const auto result = parser.stmt();
    if (!result && result.error() == error && parser.current_token().kind == stopped_at) return true;
    std::cerr << "Wrong error or token for " << source << '\n';
    return false;
}

bool deep_tree(eval::EvalContext& ctx) {
    // 左结合链会使节点表和工作栈多次扩容，只保留编号。
    constexpr int depth = 16384;
    std::string text = "1";
    for (int i = 0; i < depth; ++i) text += "+1";
    FileTable files;
    files.add("deep.c", text);
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("deep.c")) return false;
    const auto result = parser.expr();
    if (!result || parser.current_token().kind != TokenKind::End) return false;
    auto& table = unit.expressions;
    const ExprId root = result.value();
    if (table.size() != depth * 2 + 1 || table.get(root)->first.index != 0) return false;
    std::ostringstream out;
    if (!parser.dump_expr(root, DumpFormat::SExpr, out) || out.str().size() != depth * 6 + 1) return false;
    if (!matches({"deep addition", depth + 1}, "stack_eval", eval::stack_eval(table, root, ctx))) {
        return false;
    }
    auto folded = eval::fold_expr(table, root, ctx);
    return folded && folded.value() && table.get(root)->kind == ExprKind::Integer &&
           table.get(root)->integer_value == depth + 1;
}

bool short_circuit_reach_checks(eval::EvalContext& ctx) {
    auto check = [&](std::string_view expr, bool expect_changed,
                     std::string_view expected_sexpr, EvalError expected_err = {}) {
        FileTable files;
        files.add("sc.c", "int f(int a) { return " + std::string(expr) + "; }");
        TranslationUnit unit;
        Parser parser(files, unit);
        if (!parser.open_main_file("sc.c")) return false;
        const auto fn = parser.function_definition();
        if (!fn || parser.current_token().kind != TokenKind::End) return false;
        const auto* decl = unit.functions.get(fn.value());
        if (!decl) return false;
        const auto children = unit.statements.children(decl->body);
        if (children.size() != 1) return false;
        const Stmt* ret = unit.statements.get(children.front());
        if (!ret || ret->kind != StmtKind::Return) return false;

        ctx.mode = eval::EvalMode::Required;
        const auto res = eval::fold_expr(unit.expressions, ret->expr, ctx);
        if (expected_err != EvalError{}) {
            return !res && res.error() == make_error_code(expected_err);
        }
        if (!res || res.value() != expect_changed) return false;
        std::ostringstream out;
        return parser.dump_expr(ret->expr, DumpFormat::SExpr, out) &&
               out.str() == expected_sexpr;
    };

    return check("a && (1 / 0)", false, "(&& a (/ 1 0))") &&
           check("a || (1 / 0)", false, "(|| a (/ 1 0))") &&
           check("a && (0 && (1 / 0))", true, "(&& a 0)") &&
           check("a && (1 && (1 / 0))", false, "(&& a (&& 1 (/ 1 0)))") &&
           check("a && ((2 + 3) + (1 / 0))", true, "(&& a (+ 5 (/ 1 0)))") &&
           check("(a && (1 / 0)) + (1 / 0)", false, "", EvalError::DivisionByZero);
}
} // namespace

int main() {
    eval::EvalContext ctx;
    int failures = 0;
    for (const Case& test : cases) {
        if (!run(test, ctx)) ++failures;
    }
    ExprTable table;
    if (!check_tree({"null node", 0, EvalError::NullNode}, table, {}, ctx)) ++failures;
    const ExprId invalid = table.unary(TokenKind::Star, table.integer(1, ast::int_type), ast::int_type);
    if (!check_tree({"invalid unary", 0, EvalError::InvalidOperator}, table, invalid, ctx)) ++failures;
    if (!parser_checks(ctx)) {
        std::cerr << "Statement parsing, expression ranges or dump failed\n";
        ++failures;
    }
    if (!compound_checks()) {
        std::cerr << "Compound statement shape or token consumption failed\n";
        ++failures;
    }
    if (!statement_error("1 + 2", ParserError::ExpectedSemicolon, TokenKind::End)) ++failures;
    if (!statement_error("1 2;", ParserError::ExpectedSemicolon, TokenKind::Integer)) ++failures;
    if (!statement_error("{1}", ParserError::ExpectedSemicolon, TokenKind::RBrace)) ++failures;
    if (!statement_error("{return 1}", ParserError::ExpectedSemicolon, TokenKind::RBrace)) ++failures;
    if (!statement_error("{1;", ParserError::UnexpectedEnd, TokenKind::End)) ++failures;
    if (!deep_tree(ctx)) {
        std::cerr << "Deep expression failed\n";
        ++failures;
    }
    if (!short_circuit_reach_checks(ctx)) {
        std::cerr << "Short-circuit reachability folding failed\n";
        ++failures;
    }
    const auto work_capacity = ctx.work.capacity();
    const auto values_capacity = ctx.values.capacity();
    if (!run({"3 * 4", 12}, ctx)) ++failures;
    if (ctx.work.capacity() != work_capacity || ctx.values.capacity() != values_capacity) {
        std::cerr << "Stack storage was not reused after deep evaluation\n";
        ++failures;
    }
    std::cout << std::size(cases) << " expressions, parser, folding and context reuse, "
              << failures << " failures\n";
    return failures != 0;
}
