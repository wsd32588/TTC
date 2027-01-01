/**
 * @file eval_error.hpp
 * @brief 常量求值与折叠的错误码及 std::error_code 类别。
 *
 * EvalError 描述整数常量运算或求值失败的原因，通过 CodeResult
 * （std::error_code）传播；不携带源码位置，位置由更高层诊断补充。
 * arithmetic.hpp、evaluator.cpp 和 IRBuilder 的折叠路径共用这些错误码。
 *
 * @par 数据所有权
 * 纯枚举与错误类别；无堆分配、无状态。DEFINE_ERROR_ENUM 在头文件内定义
 * inline 错误类别对象 detail::EvalErrorCategory 和 make_error_code 重载。
 *
 * @par 与其他模块的关系
 * - eval/arithmetic.hpp：溢出和除零。
 * - eval/evaluator.cpp：无效运算符、无效表达式/空节点。
 * - ir/ir_builder.cpp：Required 时传播错误；Opportunistic 时仅对
 *   Overflow/DivisionByZero 回退为保留原运算。
 * - lib/result.hpp：DEFINE_ERROR_ENUM 生成的 std::error_code 与 CodeResult。
 *
 * @par 设计约束
 * - 枚举值从 1 开始，0 保留给“无错误”（代码中常用 EvalError{} 作哨兵）；
 *   数值是内部错误码，不写入目标码。
 * - 错误消息是稳定的英文短语，供诊断/日志展示。
 * - Overflow 同时覆盖有符号溢出、无符号辅助算术的越界以及有符号
 *   INT_MIN / -1 的除余；不能仅凭错误码判断是哪一种 C 语义来源。
 */
#pragma once

#include "lib/result.hpp"

#include <cstdint>

/// 常量求值失败的类别；运算函数只在确定失败时返回。
enum class EvalError : std::int8_t {
    Overflow = 1,        ///< 结果无法用目标整数类型表示；有符号溢出、无符号辅助算术越界，以及 INT_MIN / -1 的有符号除余。
    DivisionByZero,      ///< 整数除/余的除数为 0。
    InvalidOperator,     ///< TokenKind 不是求值器支持的整数一元/二元运算符。
    InvalidExpression,   ///< 表达式种类或类型不是当前求值路径支持的整数表达式（含 DeclRef/Call）。
    NullNode,            ///< ExprId 不存在或表达式表项为空。
};

// 注册错误类别名 "eval"、消息文本以及 make_error_code(EvalError) 重载。
DEFINE_ERROR_ENUM(EvalError, "eval",
    case EvalError::Overflow:
        return "overflow";
    case EvalError::DivisionByZero:
        return "division by zero";
    case EvalError::InvalidExpression:
        return "invalid expression";
    case EvalError::InvalidOperator:
        return "invalid operator";
    case EvalError::NullNode:
        return "null node";
);
