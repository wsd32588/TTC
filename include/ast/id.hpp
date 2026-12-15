#pragma once

#include <cstdint>
#include <limits>

namespace ast {
template<class Tag>
struct Id {
    static constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t index = invalid;

    [[nodiscard]] constexpr bool valid() const noexcept { return index != invalid; }
    constexpr bool operator==(const Id&) const noexcept = default;
};

struct ExprTag;
struct StmtTag;
struct FunctionTag;
} // namespace ast

using ExprId = ast::Id<ast::ExprTag>;
using StmtId = ast::Id<ast::StmtTag>;
using FunctionId = ast::Id<ast::FunctionTag>;
