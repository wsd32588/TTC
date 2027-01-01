/**
 * @file integer_value.hpp
 * @brief 整数常量值的统一存储类型。
 *
 * @par 数据所有权
 * IntegerValue 是值类型，不拥有外部存储。
 *
 * @par 与其他模块的关系
 * 词法/求值/IR 统一用无符号 64 位保存位模式；符号性和宽度由并行的 TypeId
 * 或 IRIntType 解释，不能仅凭 IntegerValue 判断有符号含义。
 */

#pragma once

#include <cstdint>

/// 无符号 64 位整数位模式；有符号解释由使用处的类型信息决定。
using IntegerValue = std::uint64_t;
