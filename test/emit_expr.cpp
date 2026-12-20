#include "codegen/x86_64.hpp"
#include "ir/ir_builder.hpp"
#include "parser/parser.hpp"
#include "units/translation.hpp"

#include <iostream>

namespace {
// 工厂在编译期即可验证，不需要创建后端或输出流。
constexpr auto literal = MInst::Mov(Reg::Rax, -7);
constexpr auto copy = MInst::Mov(Reg::Rcx, Reg::Rax);
static_assert(literal.op == Opcode::Mov && literal.mode == OperandMode::ImmReg &&
              literal.dst == Reg::Rax && literal.imm == -7);
static_assert(copy.op == Opcode::Mov && copy.mode == OperandMode::RegReg &&
              copy.dst == Reg::Rcx && copy.src == Reg::Rax);
static_assert(MInst::Ret().mode == OperandMode::None);
static_assert(MInst::Push(Reg::Rax).mode == OperandMode::Reg);
static_assert(MInst::Sar(Reg::Rax).src == Reg::Cl && reg_str(Reg::Cl) == "cl");
} // namespace

// 给 cli.sh 生成未折叠的单函数汇编，实际执行算术指令。
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    FileTable files;
    files.add("expr.c", argv[1]);
    TranslationUnit unit;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("expr.c") || !parser.function_definition() ||
            parser.current_token().kind != TokenKind::End) {
            std::cerr << "Failed to parse " << argv[1] << '\n';
            return 1;
        }
    }
    // 与正式 -S 走同一条 IR 路径。省略折叠模式，保留运行时算术指令。
    IRBuilder builder(unit);
    const auto module = builder.lower_module();
    if (!module) {
        std::cerr << module.error().message() << '\n';
        return 1;
    }
    codegen::x86_64 backend(unit, std::cout);
    const auto result = backend.generate(module.value());
    if (!result) std::cerr << result.error().message() << '\n';
    return result ? 0 : 1;
}
