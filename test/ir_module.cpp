#include "ir/dump.hpp"
#include "ir/ir_builder.hpp"
#include "ir/ir_module.hpp"
#include "parser/parser.hpp"

#include <cstdint>
#include <iostream>
#include <sstream>
#include <string_view>
#include <system_error>

namespace {
// 调用者保留 FileTable。检查模块时，Parser、AST 和构建器都已经销毁。
CodeResult<IRModule> compile_module(FileTable& files) {
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("module.c")) {
        return std::make_error_code(std::errc::no_such_file_or_directory);
    }
    while (parser.current_token().kind != TokenKind::End) {
        const auto parsed = parser.function_definition();
        if (!parsed) return parsed.error();
    }

    IRBuilder builder(unit);
    return builder.lower_module();
}

bool check_empty() {
    FileTable files;
    files.add("module.c", "");
    const auto result = compile_module(files);
    if (!result || !result.value().functions().empty()) return false;
    std::ostringstream out;
    dump_ir(result.value(), out);
    return out.view().empty();
}

bool check_signatures() {
    FileTable files;
    files.add("module.c", "int left(void) { return 2 + 3 * 4; } "
                          "int right(void) { return 2 + 3 * 4; } "
                          "void notify(int x, int y) { return; }");
    const auto result = compile_module(files);
    if (!result) {
        std::cerr << result.error().message() << '\n';
        return false;
    }
    const IRModule& module = result.value();
    const auto functions = module.functions();
    if (functions.size() != 3) return false;

    // 计算完全相同，依然是两个有各自名字的函数。
    if (functions[0].name() != "left" || functions[1].name() != "right") return false;
    for (const auto& fn : functions.first(2)) {
        if (fn.return_type() != ast::int_type || !fn.param_types().empty()) return false;
    }
    const auto& notify = functions[2];
    const auto params = notify.param_types();
    if (notify.name() != "notify" || notify.return_type() != ast::void_type ||
        params.size() != 2 || params[0] != ast::int_type || params[1] != ast::int_type) {
        return false;
    }

    // 模块负责函数头与分隔。函数体沿用 dump_ir(IRFunction) 的格式。
    constexpr std::string_view expected =
        "int left(void) {\n"
        "%0 = mul 3, 4\n"
        "%1 = add 2, %0\n"
        "ret %1\n"
        "}\n\n"
        "int right(void) {\n"
        "%0 = mul 3, 4\n"
        "%1 = add 2, %0\n"
        "ret %1\n"
        "}\n\n"
        "void notify(int, int) {\n"
        "ret_void\n"
        "}\n";
    std::ostringstream out;
    dump_ir(module, out);
    if (out.view() == expected) return true;
    std::cerr << "Expected module:\n" << expected << "Actual module:\n" << out.view();
    return false;
}

bool check_local_ids() {
    FileTable files;
    files.add("module.c", "int first(void) { return 4294967296 + 1; } "
                          "int second(void) { return 8589934592 + 2; }");
    const auto result = compile_module(files);
    if (!result) return false;
    const auto functions = result.value().functions();
    if (functions.size() != 2) return false;

    // 两个常量池各自从 0 编号，两个 ret 也各自引用当前函数的第 0 条指令。
    auto matches = [](const IRFunction& fn, std::int64_t large, std::int32_t small) {
        const auto insts = fn.instructions();
        if (insts.size() != 2) return false;
        const auto& add = insts[0];
        const auto& ret = insts[1];
        if (add.op != IROpcode::Add || add.lhs_kind != OperandKind::Constant ||
            add.lhs.constant != ConstId{0} || add.rhs_kind != OperandKind::Immediate ||
            add.rhs.imm != small || ret.op != IROpcode::Ret ||
            ret.lhs_kind != OperandKind::Result || ret.lhs.result != InstId{0}) return false;
        const auto lhs = fn.unpack_operand(add.lhs_kind, add.lhs);
        return lhs.kind == OperandKind::Immediate && lhs.imm == static_cast<IntegerValue>(large);
    };
    return matches(functions[0], 4294967296LL, 1) && matches(functions[1], 8589934592LL, 2);
}

bool check_late_failure() {
    TranslationUnit unit;
    const auto one = unit.expressions.integer(1, ast::int_type);
    const StmtId good[] = {unit.statements.return_stmt(one)};
    const auto first = unit.functions.add_function(
        "first", ast::int_type, {}, unit.statements.compound(good), unit.namespaces.global());
    if (!first.valid()) return false;

    // 先证明前缀能成功。再给第二个函数放入当前 IR 不支持的一元 *。
    if (!IRBuilder(unit).lower_module()) return false;
    const auto unsupported = unit.expressions.unary(TokenKind::Star, one, ast::int_type);
    const StmtId bad[] = {unit.statements.return_stmt(unsupported)};
    const auto second = unit.functions.add_function(
        "second", ast::int_type, {}, unit.statements.compound(bad), unit.namespaces.global());
    if (!unsupported.valid() || !second.valid()) return false;

    const auto result = IRBuilder(unit).lower_module();
    return !result && result.error().value() != 0;
}
} // namespace

int main() {
    int failures = 0;
    if (!check_empty()) {
        std::cerr << "Empty input should produce an empty module\n";
        ++failures;
    }
    if (!check_signatures()) {
        std::cerr << "Incorrect function order, signature, lifetime or module dump\n";
        ++failures;
    }
    if (!check_local_ids()) {
        std::cerr << "Instruction IDs or constant pools leaked across functions\n";
        ++failures;
    }
    if (!check_late_failure()) {
        std::cerr << "A failed second function must fail the entire module\n";
        ++failures;
    }
    return failures != 0;
}
