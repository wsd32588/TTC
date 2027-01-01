/**
 * @file operand.hpp
 * @brief IR 操作数的未压缩形式 Operand 与紧凑存储形式 PackedData。
 *
 * @par 数据所有权
 * Operand 与 PackedData 都是值类型，不拥有外部存储。Operand 用 union 保存
 * 64 位立即数或 InstId/SlotId/LabelId；PackedData 用 union 保存 int32_t
 * 立即数或各 ID/ConstId。PackedData::constant 只是常量池下标，常量值归
 * 所属 IRFunction 的常量池所有，必须配合该 IRFunction 才能解释。
 *
 * @par 与其他模块的关系
 * IRBuilder 用 immediate/result_of/slot_of/label_of 构造 Operand；
 * IRFunction::append 将其压缩成 IRInst 中的 kind + PackedData；dump、verify
 * 和后端通过 IRFunction::unpack_operand 还原为 Operand（Constant 还原成
 * Immediate）。IRInst 只保存压缩形式，常量池由 IRFunction 持有。
 *
 * @par 设计约束
 * - kind 决定 union 当前有效的成员；读取前必须检查 kind，不能把立即数位
 *   模式当作槽编号。
 * - Constant 只存在于压缩后的表示中，不是合法输入操作数；未压缩的 Operand
 *   不提供 constant 成员。pack_operand 遇到 Constant 会断言或返回 Invalid。
 * - 默认初始化 {} 得到 Invalid 操作数；缺失的操作数统一用 Invalid 表示。
 * - 值按位保存，符号性和宽度由并行的 TypeId/IRIntType 解释，不能仅凭
 *   IntegerValue 判断 C 语义。
 */
#pragma once

#include <cstdint>
#include "lib/integer_value.hpp"
#include "id.hpp"

/// 操作数种类；Constant 只用于压缩表示，Invalid 表示缺失或失败。
enum class OperandKind : std::int8_t {
    Invalid,
#define OPERAND(Name, Wide, Packed, member) Name,
#include "def/operand_kind.def"
#undef OPERAND
    Constant, ///< 压缩后的大整数通过 PackedData::constant 引用常量池。
};

/// 未压缩的操作数：由 kind 选择 union 成员，供构造 IR 时使用。
///
/// 立即数保存完整 64 位位模式；Instruction/Slot/Label 保存强类型编号。
/// 联合体没有 Constant 成员，Constant 只出现在 IRInst 的压缩数据中。
struct Operand {
    // 下列成员由 operand_kind.def 生成；kind 决定哪个成员有效。
    union {
#define OPERAND(Name, Wide, Packed, member) Wide member;
#include "def/operand_kind.def"
#undef OPERAND
    };

    OperandKind kind; ///< 当前有效的 union 成员；Invalid 表示缺失。
};

/// 构造一个未压缩的 64 位立即数操作数；不检查是否可压缩为 32 位。
/// 小立即数可内联进 IRInst，超出 int32 的位模式在压缩时进入常量池。
[[nodiscard]] constexpr Operand immediate(IntegerValue value) noexcept {
    return {.imm = value, .kind = OperandKind::Immediate};
}

/// 构造引用同函数更早指令结果的未压缩操作数；不检查 InstId 是否属于当前函数。
/// Result 只能指向 has_result 为真的先前指令，由 verify 检查。
[[nodiscard]] constexpr Operand result_of(InstId id) noexcept {
    return {.result = id, .kind = OperandKind::Result};
}

/// 构造引用栈槽的未压缩操作数；不检查槽编号是否已分配。
/// Slot 是可读写的存储位置（形参与局部变量），不是 SSA 值；它只能放在
/// LoadSlot 的输入或 StoreSlot 的目的位置，不能直接作为普通值使用。
[[nodiscard]] constexpr Operand slot_of(SlotId id) noexcept {
    return {.slot = id, .kind = OperandKind::Slot};
}

/// 构造引用控制流标签的未压缩操作数；不检查标签是否定义。
/// Label 只用于 Label/Jmp/BrZero 的目标位置；verify 允许向前引用，但要求
/// 被引用的标签最终有定义。
[[nodiscard]] constexpr Operand label_of(LabelId id) noexcept {
    return {.label = id, .kind = OperandKind::Label};
}

[[nodiscard]] constexpr Operand call_site_of(
    CallSiteId id
) noexcept {
    return {
        .call_site = id,
        .kind = OperandKind::CallSite
    };
}

/// 压缩后的操作数数据：仅 4 字节，成员由配套的 OperandKind 选择。
///
/// Immediate 使用 int32_t，能把 64 位位模式按符号扩展还原的立即数留在指令
/// 内；其余 64 位立即数改为 Constant，数据是常量池下标。Result/Slot/Label
/// 直接保存对应编号；Invalid 时数据不被解释。
union PackedData {
    // 成员名与 Operand 相同，但 Immediate 的宽度由 int32_t 收窄。
#define OPERAND(Name, Wide, Packed, member) Packed member;
#include "def/operand_kind.def"
#undef OPERAND

    ConstId constant; ///< Constant 操作数对应的常量池编号。
};
