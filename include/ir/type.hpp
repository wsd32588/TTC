/**
 * @file type.hpp
 * @brief IR 整数运算的宽度与符号性分类。
 *
 * @par 数据所有权
 * IRIntType 是值枚举，不拥有类型表或其他外部数据；它不携带 TypeId，也不
 * 记录 C 类型的名字。TypeId 到 IRIntType 的映射由 lower_integer_type 完成。
 *
 * @par 与其他模块的关系
 * IRBuilder 根据表达式或槽的 TypeId 选择 IRIntType 写入 IRInst；verify 要求
 * LoadSlot/StoreSlot 的 int_type 与槽类型一致；x86_64 后端据此选择 32/64 位
 * 累加器以及有符号/无符号除法和比较。
 *
 * @par 设计约束
 * - 枚举只覆盖当前 IR 支持的 32 位和 64 位整数宽度及两种符号性；非整数类型
 *   和其他宽度不会进入 IR 整数运算。
 * - IRIntType 描述的是运算的结果类型（整数提升、通常算术转换之后），不是
 *   操作数在栈上的存储宽度：栈槽和结果仍统一按 64 位保存。
 * - 该值不参与 dump 的文本格式；文本中的立即数始终按有符号十进制打印。
 */
#pragma once

#include <cstdint>

/// IR 整数运算的宽度与符号性；具体宽度/符号性决定后端选取的操作。
enum class IRIntType : std::uint8_t {
    I64, ///< 64 位有符号运算。
    U64, ///< 64 位无符号运算。
    I32, ///< 32 位有符号运算。
    U32 ///< 32 位无符号运算。
};
