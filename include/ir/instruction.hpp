/**
 * @file instruction.hpp
 * @brief IR 操作码表、每条指令的共享元数据以及 12 字节的压缩指令布局。
 *
 * @par 数据所有权
 * IROpcode、IROpcodeInfo 和 IRInst 都是值类型；操作码表和元数据表是编译期
 * 常量，不拥有外部资源。IRInst 只保存操作数的压缩数据，不拥有常量池；
 * Constant 的池下标由所属 IRFunction 解释。opcode 的拼写是 string_view，
 * 指向静态字符串字面量。
 *
 * @par 与其他模块的关系
 * def/ir_instruction.def 是操作码清单：IROpcode 枚举、enum_name、kIROpcodeTable
 * 和 IROpcodeInfo 都由它展开，三者的顺序必须一致。IRFunction::append、verify、
 * dump 和后端读取 IROpcodeInfo 的字段；IRInst 通过 IRFunction 存入指令表。
 *
 * @par 设计约束
 * - IROpcode::InValid 是无效操作码；ir_opcode_info 对 InValid 和越界枚举值
 *   返回 nullptr，调用方必须先判空。IROpcode 的基础类型是 int8_t，大小为 1。
 * - IROpcodeInfo::operand_count 统计标签和槽位在内的全部操作数，最多为 2；
 *   缺失的操作数由 lhs_kind/rhs_kind == OperandKind::Invalid 表示。
 * - IRInst 固定 12 字节（4 个单字节元数据 + 2 个 4 字节 PackedData），没有
 *   填充；test/ir_instruction.cpp 断言该布局，修改字段会破坏紧凑存储假设。
 * - 元数据描述的是“这一类指令”的规则，具体操作数是否合法仍由 verify 检查。
 */
#pragma once
#include "ir/type.hpp"
#include "operand.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

/// 生成的操作码枚举；首项 InValid 表示无效，其余顺序与 kIROpcodeTable 对齐。
enum class IROpcode : std::int8_t {
#define IROPCODE(name, ...) name,
#include "def/ir_instruction.def"
#undef IROPCODE
};

/// 返回操作码的 C++ 枚举名（如 "LoadSlot"），仅用于诊断。
///
/// 该拼写不同于 IROpcodeInfo::spelling：后者是 dump 使用的小写 IR 拼写。
/// 未登记的枚举值返回 "Unknown"；InValid 返回 "InValid"。
constexpr std::string_view enum_name(IROpcode op) noexcept {
    switch (op) {
#define IROPCODE(name, ...) case IROpcode::name: return #name;
#include "def/ir_instruction.def"
#undef IROPCODE
    }
    return "Unknown";
}

/// 同一种操作码的所有指令共享的规则记录，由 def/ir_instruction.def 逐行生成。
struct IROpcodeInfo {
    std::string_view spelling; ///< dump 使用的小写拼写（如 "add"）；非空。
    std::uint8_t operand_count; ///< 操作数个数（含槽和标签）；0、1 或 2。
    bool has_result; ///< 指令是否产生可被 InstId 引用的结果；与函数返回类型无关。
    bool commutative; ///< 左右操作数是否可交换；当前仅记录元数据，不改写顺序。
    bool terminator; ///< 是否结束直线控制流；BrZero 另有一条顺序落入的出口。
};

// 下标与 IROpcode 枚举值一一对应：两者由同一份 def 按相同顺序展开。
inline constexpr IROpcodeInfo kIROpcodeTable[] = {
#define IROPCODE(name, str, count, result, commutes, terminates) \
    {#str, count, result, commutes, terminates},
#include "def/ir_instruction.def"
#undef IROPCODE
};

/// 按操作码取元数据；InValid、未知操作码或越界值返回 nullptr。
[[nodiscard]] constexpr const IROpcodeInfo* ir_opcode_info(IROpcode op) noexcept {
    if (op == IROpcode::InValid) {
        return nullptr;
    }
    const auto index = static_cast<std::size_t>(op);
    return index < std::size(kIROpcodeTable) ? &kIROpcodeTable[index] : nullptr;
}



/// 压缩后的单条指令：4 字节元数据 + 两个 4 字节压缩操作数，共 12 字节。
///
/// int_type 记录整数提升和通常算术转换后的结果类型，操作数和栈槽仍可用
/// 64 位保存；Label/Jmp/BrZero/Ret/RetNoValue 不使用该字段。
///
/// @invariant 缺失的操作数由 lhs_kind/rhs_kind == OperandKind::Invalid 表示；
///            operand_count 决定哪些位置必须有操作数，由 append 维持、
///            由 verify 复核。
/// @invariant Constant 操作数的常量池下标属于保存该 IRInst 的 IRFunction。
/// @note 12 字节布局由下面的 static_assert 固定；test/ir_instruction.cpp 还
///       断言了 IROpcode(1)、PackedData(4) 和 IRInst(12)。
struct IRInst {
    IROpcode op; ///< 操作码；InValid/未知值会被 verify 拒绝。
    OperandKind lhs_kind; ///< 左操作数种类；缺失时为 Invalid。
    OperandKind rhs_kind; ///< 右操作数种类；缺失时为 Invalid。
    IRIntType int_type; ///< 运算的结果整数类型；槽访问须与槽类型一致。

    PackedData lhs; ///< 压缩后的左操作数；有效成员由 lhs_kind 决定。
    PackedData rhs; ///< 压缩后的右操作数；有效成员由 rhs_kind 决定。
};
static_assert(sizeof(IRInst) == 12);
