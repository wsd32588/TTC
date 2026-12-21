#pragma once
#include "ast/id.hpp"
#include "platform/type_info.hpp"
#include "ast/builtin_type.hpp"

namespace sema {
constexpr unsigned builtin_type_rank(TypeId type) noexcept {
    switch (type.index) {
#define BUILTIN_TYPE(Name, id, spelling, rank) \
        case ast::id.index: return rank;
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
        default:
            return 0;
    }
}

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

}
