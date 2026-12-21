#pragma once

#include "ast/id.hpp"

#include <iterator>
#include <string_view>

namespace ast {
// 表和枚举按同一份定义展开，直接用 TypeId 索引即可。
inline constexpr std::string_view kBuiltinTypeNames[] = {
#define BUILTIN_TYPE(Name, id, spelling, rank) #spelling,
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

[[nodiscard]] constexpr bool is_builtin_type(TypeId id) noexcept {
    return id.index < std::size(kBuiltinTypeNames);
}

[[nodiscard]] constexpr std::string_view type_spelling(TypeId id) noexcept {
    if (!is_builtin_type(id)) return "<invalid-type>";
    return kBuiltinTypeNames[id.index];
}
} // namespace ast
