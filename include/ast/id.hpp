#pragma once

#include <cstdint>
#include <limits>

namespace ast {
template<class Tag>
struct Id {
    static constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t index = invalid;

    [[nodiscard]] constexpr bool valid() const noexcept { return index != invalid; }
    [[nodiscard]] constexpr bool is_invalid() const noexcept { return index == invalid; }
    constexpr bool operator==(const Id&) const noexcept = default;
};

struct ExprTag;
struct StmtTag;
struct FunctionDeclTag;
struct TypeTag;
struct VarDeclTag;
struct NamespaceTag;
} // namespace ast

using ExprId = ast::Id<ast::ExprTag>;
using StmtId = ast::Id<ast::StmtTag>;
using FuncDeclId = ast::Id<ast::FunctionDeclTag>;
using TypeId = ast::Id<ast::TypeTag>;
using VarDeclId = ast::Id<ast::VarDeclTag>;
using NamespaceId = ast::Id<ast::NamespaceTag>;

namespace ast {
// 内置类型占用从 0 开始的一段 TypeId。函数签名仍统一保存 TypeId。
enum class BuiltinType : std::uint32_t {
#define BUILTIN_TYPE(Name, id, spelling, rank) Name,
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

#define BUILTIN_TYPE(Name, id, spelling, rank) \
    inline constexpr TypeId id{static_cast<std::uint32_t>(BuiltinType::Name)};
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
} // namespace ast
