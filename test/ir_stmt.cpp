#include "ir/dump.hpp"
#include "ir/function.hpp"
#include "ir/ir_builder.hpp"
#include "parser/parser.hpp"

#include <cstddef>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
bool check_body(std::string_view source, std::size_t child_count, bool terminated,
                std::string_view expected_ir) {
    FileTable files;
    files.add("stmt.c", std::string(source));
    TranslationUnit unit;
    StmtId body;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("stmt.c")) return false;
        const auto parsed = parser.function_definition();
        if (!parsed || parser.current_token().kind != TokenKind::End) {
            std::cerr << "Incomplete parse of " << source << '\n';
            return false;
        }
        const auto* decl = unit.functions.get(parsed.value());
        if (!decl) return false;
        body = decl->body;
    }
    // 先确认 Parser 保留了所有外层语句，包括嵌套 return 之后的语句。
    if (unit.statements.children(body).size() != child_count) {
        std::cerr << "Unexpected AST child count for " << source << '\n';
        return false;
    }

    IRFunction fn;
    IRBuilder builder(unit);
    const auto result = builder.lower_stmt(body, fn);
    std::ostringstream out;
    dump_ir(fn, out);
    if (result && result.value() == terminated && out.view() == expected_ir) return true;

    std::cerr << source << "\nExpected terminated=" << terminated << ", got ";
    if (result) std::cerr << result.value();
    else std::cerr << result.error().message();
    std::cerr << "\nExpected IR:\n" << expected_ir << "Actual IR:\n" << out.view();
    return false;
}

bool check_flow() {
    const bool nested = check_body(
        "int main(void) { 1 + 2; { return 3 * 4; } return 5; }", 3, true,
        "%0 = add 1, 2\n%1 = mul 3, 4\nret %1\n");
    const bool continued = check_body(
        "int main(void) { { 1 + 2; } return 5; }", 2, true,
        "%0 = add 1, 2\nret 5\n");
    const bool fallthrough = check_body(
        "int main(void) { { 1 + 2; } }", 1, false, "%0 = add 1, 2\n");
    return nested && continued && fallthrough;
}

bool check_error(const TranslationUnit& unit, StmtId id, std::string_view name) {
    IRFunction fn;
    IRBuilder builder(unit);
    const auto result = builder.lower_stmt(id, fn);
    if (!result && fn.instructions().empty()) return true;
    std::cerr << name << " expected Err without instructions, got ";
    if (result) std::cerr << "Ok(" << std::boolalpha << result.value() << ')';
    else std::cerr << result.error().message();
    std::cerr << '\n';
    dump_ir(fn, std::cerr);
    return false;
}

bool check_errors() {
    TranslationUnit unit;
    // 手工构造当前 IR 不支持的一元 *，检查 lower_expr 的错误能否传到语句层。
    const auto one = unit.expressions.integer(1, ast::int_type);
    const auto unsupported = unit.expressions.unary(TokenKind::Star, one ,ast::int_type);
    const auto expression = unit.statements.expressions(unsupported);
    const auto ret = unit.statements.return_stmt(unsupported);
    const StmtId children[] = {expression, unit.statements.return_stmt(one)};
    const auto block = unit.statements.compound(children);
    if (!unsupported.valid() || !ret.valid() || !block.valid()) return false;

    const bool invalid = check_error(unit, {}, "Invalid StmtId");
    const bool expression_error = check_error(unit, expression, "Expression");
    const bool return_error = check_error(unit, ret, "Return");
    const bool block_error = check_error(unit, block, "Compound");

    // 内层循环体失败时，两个 lower_stmt 都必须先恢复各自的跳转目标。
    const auto inner = unit.statements.do_stmt(one, expression);
    const auto outer = unit.statements.while_stmt(one, inner);
    const auto empty_stmt = unit.statements.expressions({});
    const auto for_no_init = unit.statements.for_stmt({}, {}, {}, empty_stmt);
    const auto for_bad_init = unit.statements.for_stmt(StmtId{999}, {}, {}, empty_stmt);
    const auto for_outer = unit.statements.for_stmt({}, one, {}, inner);
    IRBuilder builder(unit);
    IRFunction fn;
    if (!outer.valid() || !for_no_init.valid() || for_bad_init.valid() || !for_outer.valid() ||
        builder.lower_stmt(outer, fn) || !builder.loops_.empty() ||
        builder.lower_stmt(for_outer, fn) || !builder.loops_.empty()) {
        std::cerr << "Nested loop error did not propagate or leaked a loop context\n";
        return false;
    }
    return invalid && expression_error && return_error && block_error;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode = argv[1];
    if (mode == "flow") return check_flow() ? 0 : 1;
    if (mode == "errors") return check_errors() ? 0 : 1;
    return 2;
}
