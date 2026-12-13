#pragma once

#include "result.hpp"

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
        return "could not division by zero";
    case EvalError::InvalidExpression:
        return "invaild expression";
    case EvalError::InvalidOperator:
        return "invaild oprearor";
    case EvalError::NullNode:
        return "null node";
);
