#include "ir/verify.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"


namespace {
CodeResult<void> verify_operand(
    std::span<const IRInst> previous,
    std::size_t const_count,
    OperandKind kind,
    const PackedData& data
) {
    switch (kind) {
        case OperandKind::Invalid:
        case OperandKind::Immediate:
            break;
        case OperandKind::Result: {
            if (data.result.index >= previous.size()) {
                return std::make_error_code(std::errc::result_out_of_range);
            }

            const auto& producer = previous[data.result.index];
            const IROpcodeInfo* info = ir_opcode_info(producer.op);
            if (!info || !info->has_result) {
                return CodeResult<void>::Err(
                    std::make_error_code(std::errc::invalid_argument)
                );
            }
            break;
        }
        case OperandKind::Constant: {
            if(data.constant.index >= const_count) {
                return CodeResult<void>::Err(
                    std::make_error_code(std::errc::result_out_of_range)
                );
            }
            break;
        }
        case OperandKind::Label:
        case OperandKind::Slot:
            return std::make_error_code(
                std::errc::operation_not_supported
            );
        default:
            return std::make_error_code(std::errc::invalid_argument);
    }

    return CodeResult<void>::Ok();
}
}
CodeResult<void> verify(const IRFunction& fn) {
    const auto insts = fn.instructions();
    const auto const_count = fn.consts_size();
    if (insts.empty()) {
        return std::make_error_code(
            std::errc::invalid_argument
        );
    }
    for (std::size_t i = 0; i < insts.size(); ++i) {
        const auto& inst = insts[i];
        const auto previous = insts.first(i);
        const auto* info = ir_opcode_info(inst.op);

        if (!info) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        if (inst.op == IROpcode::LoadSlot ||
            inst.op == IROpcode::StoreSlot ||
            inst.op == IROpcode::Label ||
            inst.op == IROpcode::Jmp ||
            inst.op == IROpcode::BrZero) {
            return std::make_error_code(
                std::errc::operation_not_supported
            );
        }

        const bool is_last = i + 1 == insts.size();

        if (info->terminator != is_last) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        const auto count = info->operand_count;
        const bool has_lhs = inst.lhs_kind != OperandKind::Invalid;
        const bool has_rhs = inst.rhs_kind != OperandKind::Invalid;

        if (count > 2 ||
            has_lhs != (count >= 1) ||
            has_rhs != (count == 2)) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        TRY_VOID(verify_operand(
            previous, const_count, inst.lhs_kind, inst.lhs));
        TRY_VOID(verify_operand(
            previous, const_count, inst.rhs_kind, inst.rhs));
    }
    return CodeResult<void>::Ok();
}

CodeResult<void> verify(const IRModule &module) {
    const std::span<const IRFunction> functions = module.functions();
    for (const auto& function : functions) {
        TRY_VOID(verify(function));
    }

    return CodeResult<void>::Ok();
}
