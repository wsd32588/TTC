#include "codegen/x86_64.hpp"
#include "lib/unsupported.hpp"

#include "codegen/stack_frame.hpp"
#include "platform/platform.hpp"

#include <ostream>
#include <system_error>



namespace codegen {
void dump(std::ostream& os) {
    os << "line 1\n" << "line 2\n";
}

void x86_64::emit_address(Reg base, std::int32_t disp) {
    out_ << '[' << reg_str(base);
    if (disp > 0) out_ << '+';
    if (disp != 0) out_ << disp;
    out_ << ']';
}

void x86_64::emit(const MInst& inst) {
    out_ << "    " << opcode_spelling(inst.op);

    switch (inst.mode) {
    case OperandMode::None:
        break;
    case OperandMode::Reg:
        out_ << ' ' << reg_str(inst.dst);
        break;

    case OperandMode::RegReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << reg_str(inst.src);
        break;

    case OperandMode::ImmReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << inst.imm;
        break;
    case OperandMode::RegMem:
        out_ << ' ' << reg_str(inst.dst)
            << ", " << reg_ptr_prefix(inst.dst);
        emit_address(inst.src, inst.reserved);
        break;

    case OperandMode::MemReg:
        out_ << ' ' << reg_ptr_prefix(inst.src);
        emit_address(inst.dst, inst.reserved);
        out_ << ", " << reg_str(inst.src);
        break;
    case OperandMode::Label:
        out_ << " .L" << current_function_ << '_' << inst.imm;
        break;
    }
    out_ << '\n';
}

CodeResult<void> x86_64::store_parameters(
    const IRFunction& fn,
    const StackFrame& frame
) {
    const auto params = fn.param_types();
    const auto& platform = kDefaultPlatform;

    if (params.size() > platform.max_reg_args) {
        return std::make_error_code(
            std::errc::operation_not_supported
        );
    }

    for (size_t i = 0; i < params.size(); ++i) {
        const Reg src = platform.arg_regs[i];
        const SlotId slot{static_cast<std::uint32_t>(i)};
        const auto offset = frame.slot_offset(slot);
        emit(MInst::Mov(
            Reg::Rbp,
            static_cast<std::int32_t>(offset),
            src
        ));
    }

    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::generate(const IRModule& module) {
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const auto& func : module.functions()) {
        TRY_VOID(emit_function(func));
    }
    out_ << ".section .note.GNU-stack,\"\",@progbits\n";
    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::emit_function(const IRFunction& fn) {
    const auto insts = fn.instructions();

    current_function_ = fn.name();
    const auto frame = TRY(layout_frame(
        fn.slot_count(),
        insts.size() - 1,
        kDefaultPlatform.stack_alignment
    ));

    out_ << ".globl " << fn.name() << '\n';
    out_ << fn.name() << ":\n";
     
    emit_prologue(frame.frame_size);

    TRY_VOID(store_parameters(fn, frame));

    for (std::uint32_t i = 0; i < insts.size(); ++i) {
        TRY_VOID(emit_inst(fn, InstId{i}, frame));
    }

    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::load_operand(
    const Operand& operand,
    Reg dst,
    const StackFrame& frame
) {
    switch (operand.kind) {
        case OperandKind::Immediate:
            // Mov 以有符号十进制打印立即数，保留完整的 64 位位模式。
            emit(MInst::Mov(dst, static_cast<std::int64_t>(operand.imm)));
            return CodeResult<void>::Ok();

        case OperandKind::Result:
            emit(MInst::Mov(
                dst,
                Reg::Rbp,
                static_cast<std::int32_t>(
                    frame.result_offset(operand.result)
                )
            ));
            return CodeResult<void>::Ok();
        case OperandKind::Slot:
            emit(MInst::Mov(
                dst,
                Reg::Rbp,
                static_cast<std::int32_t>(
                    frame.slot_offset(operand.slot)
                )
            ));
            return CodeResult<void>::Ok();
        default:
            return std::make_error_code(
                std::errc::invalid_argument
            );
    }
}

void x86_64::store_result(
    InstId id,
    Reg src,
    const StackFrame& frame
) {
    emit(MInst::Mov(Reg::Rbp,
        static_cast<std::int32_t>(frame.result_offset(id)),src)
    );
}

CodeResult<void> x86_64::emit_inst(
    const IRFunction& fn,
    InstId id,
    const StackFrame& frame
) {
    const IRInst& inst = fn.instructions()[id.index];

    if (inst.op == IROpcode::RetNoValue) {
        emit_epilogue();
        return CodeResult<void>::Ok();
    }

    if (inst.op == IROpcode::Jmp) {
        emit(MInst::Jmp(inst.lhs.label));
        return CodeResult<void>::Ok();
    }

    if (inst.op == IROpcode::Label) {
        out_ << ".L" << current_function_
            << '_' << inst.lhs.label.index << ":\n";
        return CodeResult<void>::Ok();
    }

    // 操作数在栈上统一保存为 64 位。运算时才选取对应宽度的子寄存器。
    TRY_VOID(load_operand(fn.unpack_operand(inst.lhs_kind, inst.lhs), Reg::Rax, frame));
    if (inst.op == IROpcode::BrZero) {
        emit(MInst::Test(Reg::Rax, Reg::Rax));
        emit(MInst::Je(inst.rhs.label));
        return CodeResult<void>::Ok();
    }
    if (inst.op == IROpcode::Ret) {
        emit_epilogue();
        return CodeResult<void>::Ok();
    }
    if (inst.rhs_kind != OperandKind::Invalid) {
        if (inst.op == IROpcode::StoreSlot) {
            const auto offset = frame.slot_offset(inst.rhs.slot);
            emit(MInst::Mov(
                Reg::Rbp,
                static_cast<std::int32_t>(offset),
                Reg::Rax));
            return CodeResult<void>::Ok();
        }
        TRY_VOID(load_operand(fn.unpack_operand(inst.rhs_kind, inst.rhs), Reg::Rcx, frame));
    }

    const bool narrow =
        inst.int_type == IRIntType::I32 ||
        inst.int_type == IRIntType::U32;
    const bool is_unsigned =
        inst.int_type == IRIntType::U32 ||
        inst.int_type == IRIntType::U64;
    const Reg acc = narrow ? Reg::Eax : Reg::Rax;
    const Reg rhs = narrow ? Reg::Ecx : Reg::Rcx;
    switch (inst.op) {
    case IROpcode::Add:
        emit(MInst::Add(acc, rhs));
        break;
    case IROpcode::Sub:
        emit(MInst::Sub(acc, rhs));
        break;
    case IROpcode::Mul:
        emit(MInst::Imul(acc, rhs));
        break;
    case IROpcode::Div:
    case IROpcode::Rem:
        // 被除数是 EDX:EAX 或 RDX:RAX。无符号除法需要高半部分为零。
        if (inst.int_type == IRIntType::U32 || inst.int_type == IRIntType::U64) {
            emit(MInst::Xor(Reg::Edx, Reg::Edx));
            emit(MInst::Div(rhs));
        } else {
            emit(narrow ? MInst::Cdq() : MInst::Cqo());
            emit(MInst::Idiv(rhs));
        }
        if (inst.op == IROpcode::Rem) {
            emit(MInst::Mov(acc, narrow ? Reg::Edx : Reg::Rdx));
        }
        break;
    case IROpcode::Neg:
        emit(MInst::Neg(acc));
        break;
    case IROpcode::BitNot:
        emit(MInst::Not(acc));
        break;
    case IROpcode::LogicNot:
        // ! 的结果是 int，但输入可能是 64 位，例如 !4294967296。
        emit(MInst::Test(Reg::Rax, Reg::Rax));
        emit(MInst::Sete(Reg::Al));
        emit(MInst::Movzx(Reg::Eax, Reg::Al));
        break;
    case IROpcode::LoadSlot:
        if (narrow) {
            emit(MInst::Mov(Reg::Eax, Reg::Eax));
        }
        break;
#define COMPARE(op, signed_inst, unsigned_inst) \
    case IROpcode::op: \
        emit(MInst::Cmp(acc, rhs)); \
        emit(is_unsigned    \
            ? MInst::unsigned_inst(Reg::Al)   \
            : MInst::signed_inst(Reg::Al)); \
            emit(MInst::Movzx(Reg::Eax, Reg::Al));  \
        break;
    #include "def/x64_compare.def"
#undef COMPARE
    default:
        if (ir_opcode_info(inst.op)) return unsupported(inst.op);
        return std::make_error_code(std::errc::invalid_argument);
    }

    // 写 EAX 已自动清零高 32 位。有符号负数还要恢复符号，供后续宽运算使用。
    if (inst.int_type == IRIntType::I32 && inst.op != IROpcode::LogicNot) {
        emit(MInst::Cdqe());
    }
    store_result(id, Reg::Rax, frame);
    return CodeResult<void>::Ok();
}

void x86_64::emit_prologue(std::size_t frame_size) {
    assert(frame_size <= std::numeric_limits<std::int32_t>::max());
    emit(MInst::Push(Reg::Rbp));
    emit(MInst::Mov(Reg::Rbp, Reg::Rsp));
    if (frame_size != 0) {
        emit(MInst::Sub(Reg::Rsp, static_cast<std::int32_t>(frame_size)));
    }
}

void x86_64::emit_epilogue() {
    emit(MInst::Leave());
    emit(MInst::Ret());
}
} // namespace codegen
