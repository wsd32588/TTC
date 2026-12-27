#include "ir/verify.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"
#include "lower_integer_type.hpp"

namespace {

struct LabelState {
    bool defined{};
    bool referenced{};
};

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
    std::vector<LabelState> labels(fn.label_count());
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

        const auto count = info->operand_count;
        const bool has_lhs = inst.lhs_kind != OperandKind::Invalid;
        const bool has_rhs = inst.rhs_kind != OperandKind::Invalid;

        if (count > 2 ||
            has_lhs != (count >= 1) ||
            has_rhs != (count == 2)) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        const bool is_last = i + 1 == insts.size();
        const bool stops = info->terminator &&
                        inst.op != IROpcode::BrZero;

        if (is_last && !stops) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // 是否为存在下一个指令为控制流却无法停止也非结束语句的非法输入
        if (!is_last && stops && insts[i + 1].op != IROpcode::Label) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // BrZero必须有下一条指令，供非零路径执行
        // Jmp 后有label或者函数结束
        // Ret / RetNoValue 后可以是Label或者函数结束
        if (inst.op == IROpcode::Label ||
            inst.op == IROpcode::Jmp ||
            inst.op == IROpcode::BrZero) {
            const bool conditional = inst.op == IROpcode::BrZero;

            const auto kind = conditional
                ? inst.rhs_kind
                : inst.lhs_kind;
            const auto& data = conditional
                ? inst.rhs
                : inst.lhs;

            if (kind != OperandKind::Label) {
                return std::make_error_code(std::errc::invalid_argument);
            }
            const LabelId id = data.label;

            if (id.index >= labels.size()) {
                return std::make_error_code(std::errc::result_out_of_range);
            }
            
            auto& state = labels[id.index];
            if (inst.op == IROpcode::Label) {
                if (state.defined) {
                    return make_error_code(std::errc::invalid_argument);
                }
                state.defined = true;
            } else {
                state.referenced = true;
            }

            if (conditional) {
                TRY(verify_operand(
                    previous, const_count, inst.lhs_kind, inst.lhs
                ));
            }
            continue;
        }

        if (inst.op == IROpcode::LoadSlot ||
            inst.op == IROpcode::StoreSlot) {
            const bool store = inst.op == IROpcode::StoreSlot;
            const auto kind = store ? inst.rhs_kind : inst.lhs_kind;
            if (kind != OperandKind::Slot) {
                return std::make_error_code(std::errc::invalid_argument);
            }

            const SlotId slot = store ? inst.rhs.slot : inst.lhs.slot;

            if (slot.index >= fn.slot_count()) {
                return std::make_error_code(std::errc::result_out_of_range);
            }

            const TypeId type = fn.slot_type(slot);
            const auto expected = TRY(lower_integer_type(type));

            if (inst.int_type != expected) {
                return make_error_code(std::errc::invalid_argument);
            }

            if (store) {
                TRY_VOID(verify_operand(
                    previous, const_count, inst.lhs_kind, inst.lhs));
            }
            continue;
        }

        TRY_VOID(verify_operand(
            previous, const_count, inst.lhs_kind, inst.lhs));
        TRY_VOID(verify_operand(
            previous, const_count, inst.rhs_kind, inst.rhs));
    }

    for (const auto& label : labels) {
        if (label.referenced && !label.defined) {
            return std::make_error_code(
                std::errc::invalid_argument
            );
        }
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
