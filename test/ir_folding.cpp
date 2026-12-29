#include "eval/eval_error.hpp"
#include "ir/dump.hpp"
#include "ir/ir_builder.hpp"
#include "ir/verify.hpp"
#include "parser/parser.hpp"

#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace {
using eval::EvalMode;

// 同一棵 AST 只解析一次。最后关闭折叠，确认前两次生成没有改写原树。
bool check_modes(std::string_view expr, std::string_view raw_ir,
                 std::string_view folded_ir, std::error_code required_error = {}) {
    FileTable files;
    files.add("fold.c", "int main(void) { return " + std::string(expr) + "; }");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("fold.c") || !parser.function_definition() ||
        parser.current_token().kind != TokenKind::End) {
        std::cerr << "Failed to parse " << expr << '\n';
        return false;
    }

    auto check = [&](std::optional<EvalMode> mode, std::string_view expected_ir,
                     std::error_code expected_error = {}) {
        IRBuilder builder(unit, mode);
        const auto module = builder.lower_module();
        const char* name = !mode ? "off" :
            *mode == EvalMode::Required ? "required" : "opportunistic";
        if (!module) {
            if (expected_error && module.error() == expected_error) return true;
            std::cerr << expr << " (" << name << "): " << module.error().message() << '\n';
            return false;
        }
        if (expected_error) {
            std::cerr << expr << " (" << name << "): expected " << expected_error.message() << '\n';
            return false;
        }
        const auto functions = module.value().functions();
        if (functions.size() != 1) {
            std::cerr << expr << " (" << name << "): expected one function\n";
            return false;
        }
        std::ostringstream out;
        dump_ir(functions.front(), out);
        if (out.view() == expected_ir) return true;
        std::cerr << expr << " (" << name << ")\nExpected IR:\n" << expected_ir
                  << "Actual IR:\n" << out.view();
        return false;
    };

    const bool required = check(EvalMode::Required, folded_ir, required_error);
    const bool opportunistic = check(EvalMode::Opportunistic, folded_ir);
    const bool off = check(std::nullopt, raw_ir);
    return required && opportunistic && off;
}

bool check_program_required(std::string_view source, std::error_code required_error = {}) {
    FileTable files;
    files.add("fold_sc.c", std::string(source));
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("fold_sc.c") || !parser.translation_unit()) {
        std::cerr << "Failed to parse " << source << '\n';
        return false;
    }

    auto run_mode = [&](std::optional<EvalMode> mode, std::error_code expected_err) {
        IRBuilder builder(unit, mode);
        const auto module = builder.lower_module();
        if (!module) {
            if (expected_err && module.error() == expected_err) return true;
            std::cerr << source << ": unexpected error " << module.error().message() << '\n';
            return false;
        }
        if (expected_err) {
            std::cerr << source << ": expected " << expected_err.message() << '\n';
            return false;
        }
        if (!verify(module.value())) {
            std::cerr << source << ": verify failed\n";
            return false;
        }
        return true;
    };

    return run_mode(EvalMode::Required, required_error) &&
           run_mode(EvalMode::Opportunistic, {}) &&
           run_mode(std::nullopt, {});
}
} // namespace

int main() {
    int failures = 0;
    if (!check_modes("2 + 3 * 4",
                     "%0 = mul 3, 4\n%1 = add 2, %0\nret %1\n",
                     "ret 14\n")) ++failures;
    if (!check_modes("-(2 + 3)",
                     "%0 = add 2, 3\n%1 = neg %0\nret %1\n",
                     "ret -5\n")) ++failures;

    // 除法保留为指令时，父节点仍须引用它，旁边的乘法可以独立折叠。
    if (!check_modes("1 / (3 - 3) + 2 * 4",
                     "%0 = sub 3, 3\n%1 = div 1, %0\n%2 = mul 2, 4\n%3 = add %1, %2\nret %3\n",
                     "%0 = div 1, 0\n%1 = add %0, 8\nret %1\n",
                     EvalError::DivisionByZero)) ++failures;
    if (!check_modes("9223372036854775807 + (2 - 1)",
                     "%0 = sub 2, 1\n%1 = add 9223372036854775807, %0\nret %1\n",
                     "%0 = add 9223372036854775807, 1\nret %0\n",
                     EvalError::Overflow)) ++failures;
    if (!check_modes("-(-9223372036854775807 - 1)",
                     "%0 = neg 9223372036854775807\n%1 = sub %0, 1\n%2 = neg %1\nret %2\n",
                     "%0 = neg -9223372036854775808\nret %0\n",
                     EvalError::Overflow)) ++failures;

    if (!check_program_required("int f(void) { return (1 - 1) && (1 / 0); }")) ++failures;
    if (!check_program_required("int f(void) { return (1 + 0) || (1 / 0); }")) ++failures;
    if (!check_program_required("int f(void) { return !(0 && (1 / 0)); }")) ++failures;
    if (!check_program_required("int f(void) { return (1 + 0) && (1 / 0); }",
                                EvalError::DivisionByZero)) ++failures;
    if (!check_program_required("int f(int a) { if (a && (1 / 0)) return 1; return 2; }")) ++failures;
    if (!check_program_required("int f(int a) { if (a || (1 / 0)) return 1; return 2; }")) ++failures;
    if (!check_program_required("int f(int a) { if (!(0 && (1 / 0))) return 1; return 2; }")) ++failures;
    if (!check_program_required("int f(int a) { if ((a || 1) && (1 / 0)) return 1; return 2; }",
                                EvalError::DivisionByZero)) ++failures;
    if (!check_program_required("int f(int a) { return (a && (1 / 0)) + (1 / 0); }",
                                EvalError::DivisionByZero)) ++failures;
    // 三种折叠模式都必须产生合法的回跳，且只求值可达的循环条件。
    if (!check_program_required("int f(int n) { do { if (n) break; continue; } "
                                "while (n && 9 / n); return n; }")) ++failures;
    if (!check_program_required("int f(void) { do break; while (1 / 0); return 1; }")) ++failures;
    if (!check_program_required("int f(void) { do continue; while (1 / 0); return 1; }",
                                EvalError::DivisionByZero)) ++failures;
    if (!check_program_required("int f(void) { while (0) { 1 / 0; } do ; while (0); return 1; }")) ++failures;
    if (!check_program_required("int f(void) { for (int i = 0; 0; 1 / 0) { 1 / 0; } return 8; }")) ++failures;
    if (!check_program_required("int f(void) { for (int i = 0; 1; 1 / 0) return 5; }")) ++failures;
    if (!check_program_required("int f(void) { for (int i = 0; 1; 1 / 0) { if (i) break; continue; } return 1; }",
                                EvalError::DivisionByZero)) ++failures;
    if (!check_program_required("int f(void) { for (;;) return 7; }")) ++failures;
    if (!check_program_required("int f(void) { for (;;) {} }")) ++failures;
    if (!check_program_required("int f(void) { for (int i = 0; 1; i = i + 1) { if (i < 3) continue; return i; } }")) ++failures;
    return failures != 0;
}
