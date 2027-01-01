/**
 * @file arithmetic.hpp
 * @brief 带溢出/除零检查的整数算术原语，供常量求值与折叠使用。
 *
 * 每个函数接受具体 C++ 整数类型 T（排除 bool），返回 CodeResult<T>：成功
 * 时是数学结果，失败时是 EvalError::Overflow 或 EvalError::DivisionByZero。
 * 检查基于 std::numeric_limits<T>，不依赖宿主 C++ 的未定义行为（有符号
 * 溢出、INT_MIN / -1），因此求值器可以在宿主上安全地判断目标 C 语义。
 *
 * @par 数据所有权
 * 纯函数模板，无状态、无堆分配；参数和返回值按值传递。
 *
 * @par 与其他模块的关系
 * - eval/evaluator.cpp：有符号的 + - * / % 与一元 - 在按 T 分派后调用本文件。
 *   无符号 + - * 由 evaluator 直接按模 2^N 回绕计算，不调用 add/sub/mul；
 *   无符号 / % 仍调用 div/mod；无符号一元 - 调用 neg 的无符号重载回绕。
 * - eval/eval_error.hpp：返回的错误码。
 * - test/arithmetic.cpp：逐边界验证有符号/无符号的溢出、除零与无符号 neg
 *   回绕。
 *
 * @par 设计约束
 * - 本文件的 add/sub/mul 对无符号类型也报告 Overflow（数学值超出
 *   [0, 2^N-1] 时），它是“可表示性”检查而不是 C 的无符号回绕语义；
 *   需要 C 无符号回绕的调用方应使用 evaluator.cpp 中的模运算路径。
 * - 有符号溢出和 INT_MIN / -1 在 C 中是未定义行为；TTC 将其作为可观测的
 *   Overflow 错误报告，而不是让宿主 UB 发生。
 * - 除法/余数遵循 C 的截断向零语义；宿主 / 和 % 对已排除溢出/除零的
 *   输入即为此语义。
 * - requires (!same_as<T,bool>) 排除 bool，避免 bool 的整数提升与算术
 *   语义混淆。
 */
#pragma once

#include "eval_error.hpp"

#include "lib/integer_value.hpp"
#include <concepts>
#include <limits>
#include <type_traits>

namespace eval {

/**
 * @brief 计算 lhs + rhs，并检查 T 的可表示范围。
 * @param lhs 左操作数。
 * @param rhs 右操作数。
 * @return 成功返回数学和；超出 T 范围返回 EvalError::Overflow。
 * @pre T 是除 bool 外的整数类型（模板约束保证）。
 * @post 不修改输入；检查过程不触发宿主有符号溢出。
 *
 * @par Algorithm
 * - 无符号：lhs > max - rhs 时溢出（减法在无符号范围内完成）。
 * - 有符号：rhs>0 时检查 lhs > max - rhs；rhs<0 时检查 lhs < min - rhs；
 *   两个减法都在可表示范围内完成。
 * @note 无符号的数学和超过 max 时同样返回 Overflow；这与 C 的无符号回绕
 *       不同，见文件级说明。
 * @par Complexity O(1)。
 */
template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> add(T lhs, T rhs) noexcept {
    using Limits = std::numeric_limits<T>;

    if constexpr (std::is_unsigned_v<T>) {
        if (lhs > Limits::max() - rhs) {
            return make_error_code(EvalError::Overflow);
        }
    } else {
        if ((rhs > 0 && lhs > Limits::max() - rhs) ||
            (rhs < 0 && lhs < Limits::min() - rhs)) {
            return make_error_code(EvalError::Overflow);
        }
    }

    return CodeResult<T>::Ok(static_cast<T>(lhs + rhs));
}

/**
 * @brief 计算 lhs - rhs，并检查 T 的可表示范围。
 * @param lhs 左操作数。
 * @param rhs 右操作数。
 * @return 成功返回数学差；超出 T 范围返回 EvalError::Overflow。
 * @pre T 是除 bool 外的整数类型。
 * @post 不修改输入；检查过程不触发宿主有符号溢出。
 *
 * @par Algorithm
 * - 无符号：lhs < rhs 时下溢，返回 Overflow。
 * - 有符号：rhs<0 时检查 lhs > max + rhs；rhs>0 时检查 lhs < min + rhs。
 *   加法都在可表示范围内完成，只有通过检查才执行 lhs - rhs。
 * @note 无符号下溢也返回 Overflow（非回绕），见文件级说明。
 * @par Complexity O(1)。
 */
template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> sub(T lhs, T rhs) noexcept {
    using Limits = std::numeric_limits<T>;
    if constexpr (std::is_unsigned_v<T>) {
        if (lhs < rhs) {
            return make_error_code(EvalError::Overflow);
        }
    } else if ((rhs < 0 && lhs > Limits::max() + rhs) ||
               (rhs > 0 && lhs < Limits::min() + rhs)) {
        return make_error_code(EvalError::Overflow);
    }
    return CodeResult<T>::Ok(lhs - rhs);
}

/**
 * @brief 计算 lhs * rhs，并检查 T 的可表示范围。
 * @param lhs 左操作数。
 * @param rhs 右操作数。
 * @return 成功返回数学积；超出 T 范围返回 EvalError::Overflow。
 * @pre T 是除 bool 外的整数类型。
 * @post 不修改输入；检查过程不触发宿主有符号溢出。
 *
 * @par Algorithm
 * 1. 任一操作数为 0 时直接返回 0。
 * 2. 有符号：lhs==-1 且 rhs==min，或 rhs==-1 且 lhs==min 时返回 Overflow
 *    （乘积无法表示，且会触发宿主 UB）。
 * 3. 其余情况用除法比较代替乘法检测溢出：
 *    - lhs>0：rhs>0 检查 lhs > max/rhs；rhs<0 检查 rhs < min/lhs。
 *    - lhs<0：rhs>0 检查 lhs < min/rhs；rhs<0 检查 lhs < max/rhs。
 *    只有通过检查才执行 lhs * rhs。
 * @note 无符号溢出同样返回 Overflow（数学乘积 > max）。
 * @warning 第 3 步依赖 C++ 整数除法向零截断；min/-1 已由第 2 步排除，
 *          不会在除法中触发 UB。
 * @par Complexity O(1)。
 */
template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> mul(T lhs, T rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<T>::max();
    constexpr auto kMin = std::numeric_limits<T>::min();

    if (lhs == 0 || rhs == 0) {
        return CodeResult<T>::Ok(0);
    }
    if constexpr (std::is_signed_v<T>) {
        if ((lhs == -1 && rhs == kMin) ||
            (rhs == -1 && lhs == kMin)) {
            return make_error_code(EvalError::Overflow);
        }
    }

    if (lhs > 0) {
        if (rhs > 0
            ? (lhs > kMax / rhs)
            : (rhs < kMin / lhs)) {
            return make_error_code(EvalError::Overflow);
        }
    } else {
        if (rhs > 0
            ? (lhs < kMin / rhs)
            : (lhs < kMax / rhs)) {
            return make_error_code(EvalError::Overflow);
        }
    }
    return CodeResult<T>::Ok(lhs * rhs);
}

/**
 * @brief 计算 lhs / rhs（C 截断向零），检查除零与 INT_MIN / -1。
 * @param lhs 被除数。
 * @param rhs 除数。
 * @return 成功返回商；rhs==0 返回 DivisionByZero；有符号 min/-1 返回
 *         Overflow。
 * @pre T 是除 bool 外的整数类型。
 * @post 不修改输入；不触发宿主除零或溢出 UB。
 *
 * @par Algorithm
 * 1. rhs==0 时返回 DivisionByZero。
 * 2. 仅对有符号类型检查 lhs==min 且 rhs==-1：商无法表示，返回 Overflow。
 * 3. 返回 lhs / rhs。
 * @note 无符号除法在 rhs!=0 时没有溢出情况；余数符号与被除数一致遵循
 *       C 的截断向零规则。
 * @par Complexity O(1)。
 */
template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> div(T lhs, T rhs) noexcept {
    constexpr auto kMin = std::numeric_limits<T>::min();
    if (rhs == 0) {
        return make_error_code(EvalError::DivisionByZero);
    }

    if constexpr (std::is_signed_v<T>) {
        if (lhs == kMin && rhs == -1) {
            return make_error_code(EvalError::Overflow);
        }
    }
    return CodeResult<T>::Ok(lhs / rhs);
}

/**
 * @brief 计算 lhs % rhs（C 截断向零余数），检查除零与 INT_MIN / -1。
 * @param lhs 被除数。
 * @param rhs 除数。
 * @return 成功返回余数；rhs==0 返回 DivisionByZero；有符号 min/-1 返回
 *         Overflow。
 * @pre T 是除 bool 外的整数类型。
 * @post 不修改输入；不触发宿主零除或溢出 UB。
 *
 * @par Algorithm
 * 1. rhs==0 时返回 DivisionByZero。
 * 2. 有符号且 lhs==min、rhs==-1 时返回 Overflow：即使数学余数为 0，
 *    对应的除法商也无法表示，与 div 保持一致。
 * 3. 返回 lhs % rhs。
 * @par Complexity O(1)。
 */
template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> mod(T lhs, T rhs) noexcept {
    constexpr auto kMin = std::numeric_limits<T>::min();

    if (rhs == 0) {
        return make_error_code(EvalError::DivisionByZero);
    }

    if constexpr (std::is_signed_v<T>) {
        if (lhs == kMin && rhs == -1) {
            return make_error_code(EvalError::Overflow);
        }
    }
    return CodeResult<T>::Ok(lhs % rhs);
}

/**
 * @brief 有符号一元负号：val == min 时返回 Overflow，否则返回 -val。
 * @param val 操作数。
 * @return 成功返回 -val；val 为 T 的最小值时返回 EvalError::Overflow。
 * @pre T 是有符号整数类型（模板约束保证），且不是 bool。
 * @post 不修改输入；不触发宿主有符号溢出 UB。
 * @note 最小值取负后超出 T 的可表示范围，是 C 的未定义行为；TTC 将其作为
 *       Overflow 报告。
 * @par Complexity O(1)。
 */
template <std::signed_integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> neg(T val) noexcept {
    using Limits = std::numeric_limits<T>;
    if (val == Limits::min()) {
        return make_error_code(EvalError::Overflow);
    }
    return CodeResult<T>::Ok(-val);
}

/// 无符号一元负号：按模 2^N 回绕（T{0} - val），永不失败。
/// @param val 操作数。
/// @return 模 2^N 的相反数；val==0 时为 0。
template<std::unsigned_integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> neg(T val) noexcept {
    return CodeResult<T>::Ok(static_cast<T>(T{0} - val));
}
} // namespace eval
