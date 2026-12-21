#pragma once
#include "ast/id.hpp"
#include "platform/type_info.hpp"
#include "sema/type_view.hpp"

namespace sema {

constexpr TypeId integer_promotion(TypeId type) noexcept {
    const unsigned rank = builtin_type_rank(type);

    if (rank == 0) return {};

    if (rank >= builtin_type_rank(ast::int_type))
        return type;

    const auto& src = *type_info(type);
    const auto& dst = *type_info(ast::int_type);

    if (src.signedness == Signedness::Signed ||
        src.size < dst.size) {
        return ast::int_type;
    }

    return ast::unsigned_int_type;
}

constexpr TypeId usual_arithmetic_conversion(
    TypeId lhs,
    TypeId rhs
) noexcept {
    const auto left = types::reflect(integer_promotion(lhs));
    const auto right = types::reflect(integer_promotion(rhs));

    if (!left.is_integer() ||
        !right.is_integer()){
        return {};
    }

    if (left.id() == right.id()) {
        return left.id();
    }

    bool equal_rank = left.rank() == right.rank();
    if (!equal_rank) {
        if (left.is_signed() == right.is_signed()) {
            return left.rank() > right.rank()
                ? left.id() : right.id();
        }
    }

    const auto s = left.is_signed() ? left : right;
    const auto u = left.is_signed() ? right : left;

    if (u.rank() >= s.rank()) return u.id();
    if (s.size() > u.size()) return s.id();

    return s.unsigned_type();
}
}