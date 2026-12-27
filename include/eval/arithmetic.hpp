#pragma once

#include "eval_error.hpp"

#include "lib/integer_value.hpp"
#include <concepts>
#include <limits>
#include <type_traits>

namespace eval {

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
    } else if ((rhs < 0 && lhs > Limits::max() + rhs) ||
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

template<std::unsigned_integral T>
    requires (!std::same_as<T, bool>)
constexpr CodeResult<T> neg(T val) noexcept {
    return CodeResult<T>::Ok(static_cast<T>(T{0} - val));
}
} // namespace eval
