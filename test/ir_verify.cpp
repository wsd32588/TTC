#include "ir/verify.hpp"
#include "ir/ir_builder.hpp"
#include "parser/parser.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
using Op = IROpcode;
constexpr auto invalid = std::errc::invalid_argument;
constexpr auto out_of_range = std::errc::result_out_of_range;
constexpr auto unsupported = std::errc::operation_not_supported;
constexpr auto one = immediate(1);
constexpr auto large = immediate(4294967296LL);
constexpr auto first = result_of(InstId{0});
constexpr auto second = result_of(InstId{1});

int checks = 0;
int failures = 0;

void check(std::string_view name, const CodeResult<void>& result, std::errc expected = {}) {
    ++checks;
    if (expected == std::errc{}) {
        if (result) return;
        std::cerr << name << " expected Ok";
    } else {
        if (!result && result.error() == expected) return;
        std::cerr << name << " expected " << std::make_error_code(expected).message();
    }
    std::cerr << ", got " << (result ? "Ok" : result.error().message()) << '\n';
    ++failures;
}

// 构造用例时若 append 失败，不能把后续空函数的错误当成验证成功。
void append(IRFunction& fn, Op op, Operand lhs = {}, Operand rhs = {}) {
    if (!fn.append(op, lhs, rhs).valid()) {
        std::cerr << "Failed to append test opcode " << static_cast<int>(op) << '\n';
        std::exit(EXIT_FAILURE);
    }
}

IRFunction returning(Operand value) {
    IRFunction fn;
    append(fn, Op::Ret, value);
    return fn;
}

void check_modules() {
    check("empty module", verify(IRModule{}));
    FileTable files;
    files.add("verify.c", "int left(void) { return 2 + 3 * 4; } "
                          "int right(void) { return 8 - 3 - 2; } "
                          "void notify(int x, int y) { return; } "
                          "int main(void) {}");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("verify.c")) {
        std::cerr << "Could not open verify.c\n";
        std::exit(EXIT_FAILURE);
    }
    while (parser.current_token().kind != TokenKind::End) {
        const auto parsed = parser.function_definition();
        if (!parsed) {
            std::cerr << "verify.c: " << parsed.error().message() << '\n';
            std::exit(EXIT_FAILURE);
        }
    }
    const auto module = IRBuilder(unit).lower_module();
    if (!module || module.value().functions().size() != 4) {
        std::cerr << "Expected four functions from IRBuilder\n";
        std::exit(EXIT_FAILURE);
    }
    check("Parser -> IRBuilder -> verify", verify(module.value()));

    // 第一个函数有合法的 %0。第二个函数不能沿用它，错误要传到模块。
    IRModule broken;
    IRFunction producer;
    append(producer, Op::Add, one, one);
    append(producer, Op::Ret, first);
    broken.add_function(std::move(producer));
    broken.add_function(returning(first));
    check("invalid result in second function", verify(broken), out_of_range);
}

void check_results() {
    check("ret 1", verify(returning(one)));
    check("ret %0 references itself", verify(returning(first)), out_of_range);
    check("ret %5", verify(returning(result_of(InstId{5}))), out_of_range);

    IRFunction self;
    append(self, Op::Mul, one, one);
    append(self, Op::Add, one, second);
    append(self, Op::Ret, second);
    check("add references itself on rhs", verify(self), out_of_range);

    IRFunction forward;
    append(forward, Op::Neg, second);
    append(forward, Op::Add, one, one);
    append(forward, Op::Ret, first);
    check("reference to a later instruction", verify(forward), out_of_range);

    // 当前直线 IR 会先因第一条 ret 提前终结而报错。
    IRFunction no_value;
    append(no_value, Op::Add, one, one);
    append(no_value, Op::Ret, first);
    append(no_value, Op::Ret, second);
    check("using ret as a result", verify(no_value), invalid);
}

void check_termination() {
    check("empty function", verify(IRFunction{}), invalid);
    IRFunction no_return;
    append(no_return, Op::Add, one, one);
    check("missing return", verify(no_return), invalid);

    IRFunction bare;
    append(bare, Op::RetNoValue);
    check("ret_void", verify(bare));

    auto duplicate = returning(one);
    append(duplicate, Op::Ret, one);
    check("duplicate return", verify(duplicate), invalid);

    auto early = returning(one);
    append(early, Op::Add, one, one);
    append(early, Op::Ret, second);
    check("arithmetic after return", verify(early), invalid);
}

void check_unsupported() {
    check("ret L0", verify(returning({.label = LabelId{0}, .kind = OperandKind::Label})), unsupported);
    check("ret &0", verify(returning({.slot = SlotId{0}, .kind = OperandKind::Slot})), unsupported);

    // 全部传立即数，排除 Label / Slot 操作数本身触发的错误。
    for (const auto op : {Op::LoadSlot, Op::StoreSlot, Op::Label, Op::Jmp, Op::BrZero}) {
        const auto* info = ir_opcode_info(op);
        IRFunction fn;
        append(fn, op, one, info->operand_count == 2 ? immediate(2) : Operand{});
        if (!info->terminator) append(fn, Op::Ret, info->has_result ? first : one);
        check(info->spelling, verify(fn), unsupported);
    }
}

// 以下用例先构造合法 IR，再直接改动压缩后的指令，模拟变换过程写坏数据。
void check_constants() {
    auto fn = returning(large);
    check("ret constant 0", verify(fn));
    fn.insts_[0].lhs.constant = ConstId{1};
    check("constant index equals pool size", verify(fn), out_of_range);

    IRFunction rhs;
    append(rhs, Op::Add, one, large);
    append(rhs, Op::Ret, first);
    check("valid rhs constant", verify(rhs));
    rhs.insts_[0].rhs.constant = ConstId{};
    check("invalid rhs constant", verify(rhs), out_of_range);
}

void check_instruction_shape() {
    IRFunction binary;
    append(binary, Op::Add, one, one);
    append(binary, Op::Ret, one);
    auto& add = binary.insts_[0];
    add.op = Op::InValid;
    check("invalid opcode", verify(binary), invalid);
    add.op = static_cast<Op>(127);
    check("unknown opcode", verify(binary), invalid);
    add.op = Op::Add;
    add.rhs_kind = OperandKind::Invalid;
    check("add missing rhs", verify(binary), invalid);
    add.rhs_kind = OperandKind::Immediate;
    add.lhs_kind = OperandKind::Invalid;
    check("add missing lhs", verify(binary), invalid);

    auto unary = returning(one);
    auto& ret = unary.insts_[0];
    ret.lhs_kind = static_cast<OperandKind>(127);
    check("unknown operand kind", verify(unary), invalid);
    ret.lhs_kind = OperandKind::Invalid;
    check("ret missing lhs", verify(unary), invalid);
    ret.rhs_kind = OperandKind::Immediate;
    ret.rhs.imm = 2;
    check("ret with only rhs", verify(unary), invalid);
    ret.lhs_kind = OperandKind::Immediate;
    check("ret with extra rhs", verify(unary), invalid);
    ret.op = Op::RetNoValue;
    ret.rhs_kind = OperandKind::Invalid;
    check("ret_void with lhs", verify(unary), invalid);
}
} // namespace

int main() {
    check_modules();
    check_results();
    check_termination();
    check_unsupported();
    check_constants();
    check_instruction_shape();
    std::cout << checks << " verifier checks, " << failures << " failures\n";
    return failures != 0;
}
