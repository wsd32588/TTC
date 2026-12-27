#pragma once
#include "ast/id.hpp"
#include "ast/expr.hpp"
#include "sema/integer.hpp"

namespace sema{
inline TypeId operand_type(
    const ExprTable& table,
    const Expr& node
) noexcept {
    switch (node.kind) {
    case ExprKind::Unary:
        return sema::integer_promotion(
            table.type_of(node.children.rhs)
        );

    case ExprKind::Binary:
        return sema::usual_arithmetic_conversion(
            table.type_of(node.children.lhs),
            table.type_of(node.children.rhs)
        );

    default:
        return {};
    }
}
}