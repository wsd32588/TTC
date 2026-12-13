#pragma once

#include "ast/expr.hpp"
#include "eval_error.hpp"
#include "ast/order.hpp"
#include <cstdint>
#include <limits>

namespace eval{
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

template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> sub(T lhs, T rhs) noexcept {
    using Limits = std::numeric_limits<T>;
    if constexpr (std::is_unsigned_v<T>) {
        if (lhs < rhs) {
            return make_error_code(EvalError::Overflow);
        }
    }
    if ((rhs < 0 && lhs > Limits::max() + rhs) ||
        (rhs > 0 && lhs < Limits::min() + rhs)) {
        return make_error_code(EvalError::Overflow);
    }
    return CodeResult<T>::Ok(lhs - rhs);
}

template<std::integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> mul(T lhs, T rhs) noexcept {
    constexpr auto kMax = std::numeric_limits<T>::max();
    constexpr auto kMin = std::numeric_limits<T>::min();

    if (lhs == 0 || rhs == 0) {
        return CodeResult<T>::Ok(0);
    }
    if ((lhs == -1 && rhs == kMin) ||
        (rhs == -1 && lhs == kMin)) {
        return make_error_code(EvalError::Overflow);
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

template <std::signed_integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> neg(T val) noexcept {
    using Limits = std::numeric_limits<T>;
    if (val == Limits::min()) {
        return make_error_code(EvalError::Overflow);
    }
    return CodeResult<T>::Ok(-val);
}
}

inline CodeResult<std::int64_t> eval_expr(const Expr* node) {
    if (node == nullptr) {
        return make_error_code(EvalError::InvalidExpression);
    }
    if (node->kind == ExprKind::Integer) {
        return CodeResult<std::int64_t>::Ok(node->integer_value);
    } else if (node->kind == ExprKind::Unary) {
        using I = std::int64_t;
        const auto rhs = TRY(eval_expr(node->rhs));
        // 保证返回值不受平台影响
        switch (node->op) {
            case TokenKind::Plus:
                return CodeResult<I>::Ok(rhs);
            case TokenKind::Minus:
                return eval::sub(I{0}, rhs);
            case TokenKind::Bang:
                return CodeResult<I>::Ok(rhs == 0);
            case TokenKind::Tilde:
                return CodeResult<I>::Ok(~rhs);
            default:
                return make_error_code(EvalError::InvalidOperator);
        }
    } else {
        const auto lhs = TRY(eval_expr(node->lhs));
        const auto rhs = TRY(eval_expr(node->rhs));

        switch (node->op) {
        case TokenKind::Plus:
            return eval::add(lhs, rhs);
        case TokenKind::Minus:
            return eval::sub(lhs, rhs);
        case TokenKind::Star:
            return eval::mul(lhs, rhs);
        case TokenKind::Slash:
            return eval::div(lhs,rhs);
        case TokenKind::Modulo:
            return eval::mod(lhs, rhs);
        default:
            return make_error_code(EvalError::InvalidOperator);
        };
    }
}
