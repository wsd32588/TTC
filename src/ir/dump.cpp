#include "ir/dump.hpp"
#include "ir/function.hpp"
#include <ostream>
namespace{
static void dump_operand(
    const IRFunction& fn, const OperandKind kind,
    const PackedData data, std::ostream& out
) {

    const auto op = fn.unpack_operand(kind, data);
    switch (op.kind) {
        case OperandKind::Immediate:
            out << op.imm;
            return;
        case OperandKind::Label:
            out << 'L' << op.label.index;
            return;
        case OperandKind::Slot:
            out << '&' << op.slot.index;
            return;
        case OperandKind::Result:
            out << '%' << op.result.index;
            return;
        case OperandKind::Invalid:
            return;
        case OperandKind::Constant:
            assert(false && "Constant should have been unpacked");
            return;
    }
}
}
void dump_ir(
    const IRFunction& fn,
    std::ostream& out
) {
    const std::span<const IRInst> insts = fn.instructions();

    for (std::size_t i = 0; i < insts.size(); ++i) {
        const IRInst& inst = insts[i];
        const IROpcodeInfo* info = ir_opcode_info(inst.op);

        if (info->has_result) {
            out << '%' << i << " = ";
        }

        out << info->spelling;

        if (info->operand_count >= 1) {
            out << ' ';
            dump_operand(fn, inst.lhs_kind, inst.lhs, out);
        }

        if (info->operand_count >= 2) {
            out << ", ";
            dump_operand(fn, inst.rhs_kind, inst.rhs, out);
        }

        out << '\n';
    }
}
