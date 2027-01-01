/**
 * @file builtin_type.hpp
 * @brief 内置类型名称表、类型名拼写和宿主编译器的调试类型名辅助。
 *
 * @par 数据所有权
 * kBuiltinTypeNames 是编译期 string_view 数组，指向静态字符串字面量；所有查询
 * 只返回借用视图，不分配内存。
 *
 * @par 与其他模块的关系
 * 表与 ast/builtin_type.def 同步展开；ast::TypeId 的内置类型编号由该顺序决定。
 * platform/type_info 与 sema/type_view 按类型编号查询布局和整数等级；诊断与
 * IR dump 只在显示类型时调用 type_spelling。
 *
 * @par 设计约束
 * 非内置 TypeId（动态 TypeTable 类型）的 type_spelling 返回 "<invalid-type>"；
 * 该函数只用于诊断/打印，不能替代 TypeTable::get。type_name<T>() 依赖
 * __PRETTY_FUNCTION__/__FUNCSIG__ 的编译器格式，只作调试辅助。
 */
#pragma once

#include "ast/id.hpp"

#include <iterator>
#include <string_view>

namespace ast {
// 表和枚举按同一份定义展开，直接用 TypeId 索引即可。
/// 下标即内置 TypeId.index 的类型拼写表。
inline constexpr std::string_view kBuiltinTypeNames[] = {
#define BUILTIN_TYPE(Name, id, spelling, rank) #spelling,
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

/// 内置类型数量；动态 TypeTable 编号从该值之后开始。
constexpr std::uint32_t builtin_type_count = std::size(kBuiltinTypeNames);

/// 判断 TypeId 是否落在内置类型区间 [0, builtin_type_count)。
[[nodiscard]] constexpr bool is_builtin_type(TypeId id) noexcept {
    return id.index < builtin_type_count;
}

/// 返回内置类型拼写；非内置/非法编号返回 "<invalid-type>"，仅用于显示。
[[nodiscard]] constexpr std::string_view type_spelling(TypeId id) noexcept {
    if (!is_builtin_type(id)) return "<invalid-type>";
    return kBuiltinTypeNames[id.index];
}

/// 通过编译器 pretty function 文本提取模板参数的类型名（调试辅助）。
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
