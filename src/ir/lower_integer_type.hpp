#pragma once

#include "ast/id.hpp"
#include "eval/eval_error.hpp"
#include "ir/type.hpp"
#include "platform/target.hpp"
#include "lib/result.hpp"
#include "sema/type_view.hpp"

inline CodeResult<IRIntType> lower_integer_type(TypeId id) {
    const auto type = types::reflect(id);
    if (!type.is_integer()) return make_error_code(EvalError::InvalidExpression);
    switch (type.size() * platform::bits_per_byte) {
    case 32:
        return CodeResult<IRIntType>::Ok(type.is_signed() ? IRIntType::I32 : IRIntType::U32);
    case 64:
        return CodeResult<IRIntType>::Ok(type.is_signed() ? IRIntType::I64 : IRIntType::U64);
    default:
        return make_error_code(EvalError::InvalidExpression);
    }
}
