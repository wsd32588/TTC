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
struct FunctionDeclTag;
struct TypeTag;
} // namespace ast

using ExprId = ast::Id<ast::ExprTag>;
using StmtId = ast::Id<ast::StmtTag>;
using FuncDeclId = ast::Id<ast::FunctionDeclTag>;
using TypeId = ast::Id<ast::TypeTag>;

namespace ast {
inline constexpr TypeId int_type{0};
inline constexpr TypeId void_type{1};
} // namespace ast
