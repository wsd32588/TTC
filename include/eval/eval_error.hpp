#pragma once

#include "lib/result.hpp"

#include <cstdint>

enum class EvalError : std::int8_t {
    Overflow = 1,
    DivisionByZero,
    InvalidOperator,
    InvalidExpression,
    NullNode,
};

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
