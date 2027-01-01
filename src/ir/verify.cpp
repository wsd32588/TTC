/**
 * @file verify.cpp
 * @brief IRFunction/IRModule 的结构不变量检查实现。
 *
 * @par 数据所有权
 * 不拥有、不修改被检查的 IR，也不保存其指针。verify 为每个函数建立临时的
 * 标签状态表（std::vector<LabelState>），返回后销毁。错误按 CodeResult 返回，
 * 不向 IR 写回任何信息。
 *
 * @par 与其他模块的关系
 * 读取 IRFunction 的 instructions()/consts_size()/slot_count()/slot_type()/
 * label_count() 与 IROpcodeInfo，使用 lower_integer_type 校验槽访问类型。
 * IRBuilder 的产物应与这里的不变量一致；dump 和后端不自动调用 verify。
 *
 * @par 设计约束
 * - 只做线性扫描可判定的结构检查：操作码/操作数形状、终结与后继、
 *   标签定义/引用、Result/Constant/Label/Slot 索引范围、槽访问类型。
 * - 不做支配关系、可达性、SSA、变量活跃性或函数返回类型与 Ret 的匹配检查；
 *   Result 只要求指向线性顺序中更早且带结果的指令。
 * - 错误类别区分原因：invalid_argument（结构/形状/终结/标签/槽类型）、
 *   result_out_of_range（索引越界）、operation_not_supported（把 Label/Slot
 *   放在需要值的位置）；非整数槽类型会传播 lower_integer_type 的错误。
 * - verify 是只读的；通过验证只表示满足这些结构约束，不表示后端一定能
 *   接受或正确生成代码。
 */
#include "ir/verify.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"
#include "lower_integer_type.hpp"

namespace {

/// 单个标签在本次扫描中的定义/引用状态。
/// 支持前向引用：扫描时先记录引用，全部指令处理完后再要求被引用的标签都已
/// 定义；从未使用的已分配标签不要求出现 Label 指令。
struct LabelState {
    bool defined{}; ///< 是否已有 Label 指令定义该标签。
    bool referenced{}; ///< 是否已被 Jmp 或 BrZero 引用。
};

CodeResult<void> verify_result(
    std::span<const IRInst> previous,
    InstId id
) {
    // 只允许引用更早的指令；当前指令自身不在 previous 中，自引用和
    // 前向引用都会在这里被拒绝。
    
    if (id.index >= previous.size()) {
        return std::make_error_code(std::errc::result_out_of_range);
    }

    const auto& producer = previous[id.index];
    const IROpcodeInfo* info = ir_opcode_info(producer.op);
    if (!info || !info->has_result) {
        return CodeResult<void>::Err(
            std::make_error_code(std::errc::invalid_argument)
        );
    }
    return CodeResult<void>::Ok();
}

/**
 * @brief 检查一个普通值位置的操作数是否合法。
 * @param previous 当前指令之前的指令视图；Result 只能引用其中的指令。
 * @param const_count 当前函数常量池大小；Constant 下标必须小于它。
 * @param kind 操作数种类。
 * @param data 与 kind 配套的压缩数据。
 * @return Ok 表示该位置接受该操作数；否则返回对应错误。
 * @pre previous 是当前指令之前的指令前缀，不含当前指令本身；kind/data 配套。
 * @post 不修改任何状态。
 * @note 允许 Invalid 作为“缺失”占位（形状检查在此之前已拒绝缺操作数的指令），
 *       允许 Immediate；Result 必须指向更早且 has_result 的指令；Constant 的
 *       下标必须在池内；Label/Slot 不能直接作为值，返回
 *       operation_not_supported。
 * @warning 不检查结果类型宽度，也不检查 Constant 的具体值。
 * @par Complexity
 * O(1)。
 */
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
            // 只允许引用更早的指令；当前指令自身不在 previous 中，自引用和
            // 前向引用都会在这里被拒绝。
            TRY_VOID(verify_result(previous, data.result));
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

/**
 * @brief 检查单个函数的结构不变量。
 *
 * @param fn 要检查的函数。
 * @return 全部满足时 Ok；否则返回第一个发现的错误。
 * @pre 不要求 fn 已通过其他检查；任意由 IRFunction 构造或测试改写的数据都应
 *      被安全拒绝而不是越界读取。
 * @post 不修改 fn；空函数被视为无效。
 *
 * @par 检查规则
 * - 指令表非空；每条指令操作码有效，且 operand_count 与 lhs/rhs 的存在性一致。
 * - 最后一条指令必须是 Ret、RetNoValue 或 Jmp；BrZero 必须还有顺序落入的
 *   下一条指令，因此不能位于末尾。Jmp/Ret/RetNoValue 之后的指令必须是 Label。
 * - Label/Jmp/BrZero 的目标必须在已分配标签范围内；同一标签只能定义一次；
 *   被 Jmp/BrZero 引用的标签在函数结束时必须有定义；未使用的已分配标签可
 *   不定义。
 * - LoadSlot/StoreSlot 的槽位操作数种类正确、槽下标在 slot_count() 内，且
 *   int_type 等于 lower_integer_type(slot_type(slot))。
 * - 其余操作数是值：Result 必须引用更早且 has_result 的指令，Constant 必须
 *   在常量池内，Immediate 合法，Label/Slot 被拒绝（operation_not_supported）。
 *
 * @par 不检查的内容
 * 不检查支配关系、可达性、SSA，不检查返回指令与函数签名是否匹配，不检查
 * 其他指令的 int_type 与操作数类型（LoadSlot/StoreSlot 除外），也不检查
 * 跨函数关系。通过 verify 只表示满足上述结构约束，不保证后端正确生成代码。
 *
 * @par Complexity
 * O(指令数 + label_count()) 时间，O(label_count()) 额外空间。
 * @see verify(const IRModule&), dump_ir
 */
CodeResult<void> verify(const IRFunction& fn) {
    const auto insts = fn.instructions();
    const auto const_count = fn.consts_size();
    // 标签状态按已分配标签数预先建立；未分配的下标不会出现在标签操作数中。
    std::vector<LabelState> labels(fn.label_count());
    if (insts.empty()) {
        // 空函数没有终止指令，即使签名合法也不接受。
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
        // 会阻断顺序执行的终结指令。BrZero 虽标记为 terminator，但有顺序
        // 落入下一条指令的出口，因此不在此列，另行要求它不能位于末尾。
        const bool stops = info->terminator &&
                        inst.op != IROpcode::BrZero;

        if (is_last && !stops) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // Jmp/Ret/RetNoValue 之后不能再顺序执行普通指令，只能从新基本块的
        // Label 开始；否则前一条指令的终止规则被破坏。
        if (!is_last && stops && insts[i + 1].op != IROpcode::Label) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // Label/Jmp/BrZero 把标签放在专门的操作数位置：Label/Jmp 用 lhs，
        // BrZero 用 rhs 作目标、lhs 作条件；它们不走通用的值检查。
        if (inst.op == IROpcode::Label ||
            inst.op == IROpcode::Jmp ||
            inst.op == IROpcode::BrZero) {
            // BrZero 是唯一带条件操作数的分支，目标在右侧；其余两者目标在左侧。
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
            
            // Label 登记定义，Jmp/BrZero 登记引用；重定义立即拒绝，未定义
            // 的引用在扫描结束后统一检查，因此允许向前跳转。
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
                // BrZero 的条件是值操作数，仍需通过通用检查；Label/Jmp 的
                // 非标签操作数位置已由 operand_count 形状检查保证为空。
                TRY(verify_operand(
                    previous, const_count, inst.lhs_kind, inst.lhs
                ));
            }
            continue;
        }

        // LoadSlot 的槽在 lhs、StoreSlot 的槽在 rhs，值在 lhs；槽类型决定
        // 该指令必须使用的 IRIntType，不能只看操作数种类。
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
            // 非整数/不支持的槽类型会经 lower_integer_type 返回 EvalError；
            // 这里让该错误按原类别传播，而不是改写成 invalid_argument。
            const auto expected = TRY(lower_integer_type(type));

            if (inst.int_type != expected) {
                return make_error_code(std::errc::invalid_argument);
            }

            if (store) {
                // StoreSlot 的值在 lhs；槽本身在 rhs，已在此处单独检查。
                TRY_VOID(verify_operand(
                    previous, const_count, inst.lhs_kind, inst.lhs));
            }
            continue;
        }
        if (inst.op == IROpcode::Call ||
            inst.op == IROpcode::CallVoid) {
            if (inst.lhs_kind != OperandKind::CallSite) {
                return make_error_code(std::errc::operation_canceled);
            }
            if(!fn.call_site(inst.lhs.call_site)) {
                return make_error_code(std::errc::invalid_argument);
            }

            const auto args = fn.arguments(inst.lhs.call_site);
            for (const Operand& arg : args) {
                if (arg.kind == OperandKind::Immediate) {
                    continue;
                }

                if (arg.kind != OperandKind::Result) {
                    return std::make_error_code(std::errc::invalid_argument);
                }

                TRY_VOID(verify_result(previous, arg.result));
            }

            continue;
        }

        // 其余指令的 lhs/rhs 都是值操作数；缺失的位置已由形状检查排除。
        TRY_VOID(verify_operand(
            previous, const_count, inst.lhs_kind, inst.lhs));
        TRY_VOID(verify_operand(
            previous, const_count, inst.rhs_kind, inst.rhs));
    }

    // 前向引用在全部指令扫描完后统一确认；只有被引用的标签才要求定义。
    for (const auto& label : labels) {
        if (label.referenced && !label.defined) {
            return std::make_error_code(
                std::errc::invalid_argument
            );
        }
    }
    return CodeResult<void>::Ok();
}

/**
 * @brief 按顺序检查模块中的每个函数。
 * @param module 要检查的模块；空模块通过。
 * @return 全部函数通过时 Ok；否则返回第一个失败函数的错误。
 * @post 不修改模块；不检查函数之间的重名、调用或签名一致性，也不汇总多个
 *       错误，遇到失败立即返回。
 * @par Complexity
 * O(总指令数 + 各函数标签数)。
 * @see verify(const IRFunction&)
 */
CodeResult<void> verify(const IRModule &module) {
    const std::span<const IRFunction> functions = module.functions();
    for (const auto& function : functions) {
        TRY_VOID(verify(function));
    }

    return CodeResult<void>::Ok();
}
