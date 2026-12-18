#include "ir/instruction.hpp"

#include <iostream>

namespace {
using Op = IROpcode;
static_assert(sizeof(Op) == 1 && sizeof(PackedData) == 4 && sizeof(IRInst) == 12);
static_assert(OperandKind::Constant != OperandKind::Immediate);

constexpr auto* add = ir_opcode_info(Op::Add);
static_assert(add->spelling == "add" && add->operand_count == 2 && add->has_result);
static_assert(add->commutative && !add->terminator);
static_assert(!ir_opcode_info(Op::Sub)->commutative);
static_assert(ir_opcode_info(Op::Mul)->commutative);
static_assert(ir_opcode_info(Op::CmpEq)->commutative);
static_assert(!ir_opcode_info(Op::CmpLt)->commutative);
static_assert(ir_opcode_info(Op::BitNot)->spelling == "bitnot");
static_assert(ir_opcode_info(Op::LogicNot)->spelling == "logicnot");

constexpr auto* load = ir_opcode_info(Op::LoadSlot);
constexpr auto* store = ir_opcode_info(Op::StoreSlot);
static_assert(load->operand_count == 1 && load->has_result);
static_assert(store->operand_count == 2 && !store->has_result && !store->terminator);

static_assert(!ir_opcode_info(Op::Label)->terminator);
static_assert(ir_opcode_info(Op::Jmp)->terminator);
static_assert(ir_opcode_info(Op::BrZero)->terminator && ir_opcode_info(Op::BrZero)->operand_count == 2);
static_assert(ir_opcode_info(Op::Ret)->terminator && !ir_opcode_info(Op::Ret)->has_result);
constexpr auto* ret_void = ir_opcode_info(Op::RetNoValue);
static_assert(ret_void->terminator && !ret_void->has_result && ret_void->operand_count == 0);
static_assert(ir_opcode_info(static_cast<Op>(-1)) == nullptr);
static_assert(ir_opcode_info(static_cast<Op>(std::size(kIROpcodeTable))) == nullptr);
} // namespace

int main() {
    for (const auto& info : kIROpcodeTable) {
        if (info.spelling.empty() || info.operand_count > 2 ||
            (info.commutative && info.operand_count != 2)) {
            std::cerr << "Invalid IR opcode metadata for " << info.spelling << '\n';
            return 1;
        }
    }
    std::cout << std::size(kIROpcodeTable) << " IR opcodes, sizeof(IRInst)=" << sizeof(IRInst) << '\n';
}
