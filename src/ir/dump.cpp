#include "ir/dump.hpp"
#include "ast/builtin_type.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"

#include <ostream>

namespace {
void dump_operand(
    const IRFunction& fn, const OperandKind kind,
    const PackedData data, std::ostream& out
) {

    const auto op = fn.unpack_operand(kind, data);
    switch (op.kind) {
        case OperandKind::Immediate:
            out << static_cast<std::int64_t>(op.imm);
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
} // namespace

void dump_ir(
    const IRFunction& fn,
    std::ostream& out
) {
    const std::span<const IRInst> insts = fn.instructions();

    for (std::size_t i = 0; i < insts.size(); ++i) {
        const IRInst& inst = insts[i];
        const IROpcodeInfo* info = ir_opcode_info(inst.op);
        assert(info != nullptr && "dump_ir expects valid opcodes");
        if (!info) {
            out << "<invalid>\n";
            continue;
        }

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

void dump_ir(
    const IRModule& module, std::ostream& out
) {
    const auto functions = module.functions();
    for (std::size_t i = 0; i < functions.size(); ++i) {
        if (i != 0) out << '\n';
        const IRFunction& fn = functions[i];
        out << ast::type_spelling(fn.return_type()) << ' ' << fn.name() << '(';

        // Parser 把 () 和 (void) 都保存为空形参表，转储统一写作 (void)。
        const auto params = fn.param_types();
        if (params.empty()) out << ast::type_spelling(ast::void_type);
        for (std::size_t j = 0; j < params.size(); ++j) {
            if (j != 0) out << ", ";
            out << ast::type_spelling(params[j]);
        }
        out << ") {\n";
        dump_ir(fn, out);
        out << "}\n";
    }
}
