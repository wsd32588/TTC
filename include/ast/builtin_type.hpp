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

constexpr std::uint32_t builtin_type_count = std::size(kBuiltinTypeNames);

[[nodiscard]] constexpr bool is_builtin_type(TypeId id) noexcept {
    return id.index < builtin_type_count;
}

[[nodiscard]] constexpr std::string_view type_spelling(TypeId id) noexcept {
    if (!is_builtin_type(id)) return "<invalid-type>";
    return kBuiltinTypeNames[id.index];
}

template <typename T>
constexpr std::string_view type_name() {
#if defined(__clang__)
    std::string_view p = __PRETTY_FUNCTION__;
    constexpr std::string_view prefix = "std::string_view type_name() [T = ";
    constexpr std::string_view suffix = "]";
#elif defined(__GNUC__)
    std::string_view p = __PRETTY_FUNCTION__;
    constexpr std::string_view prefix = "constexpr std::string_view type_name() [with T = ";
    constexpr std::string_view suffix = "; std::string_view = std::basic_string_view<char>]";
#elif defined(_MSC_VER)
    std::string_view p = __FUNCSIG__;
    constexpr std::string_view prefix = "class std::basic_string_view<char,struct std::char_traits<char> > __cdecl type_name<";
    constexpr std::string_view suffix = ">(void)";
#else
#error "Unsupported compiler"
#endif
    p.remove_prefix(prefix.size());
    p.remove_suffix(suffix.size());
    return p;
}
} // namespace ast
