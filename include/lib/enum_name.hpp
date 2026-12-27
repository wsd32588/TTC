#pragma once

#include <string_view>
#include <type_traits>

// 无 .def 的枚举常量仅用于调试。运行时变量仍通过各模块的 enum_name(E) 查询。
template<auto Value>
    requires std::is_enum_v<decltype(Value)>
consteval std::string_view enum_name() noexcept {
#if defined(__clang__) || defined(__GNUC__)
    constexpr std::string_view signature = __PRETTY_FUNCTION__;
    constexpr std::string_view marker = "Value = ";
    constexpr auto begin = signature.find(marker);
    if (begin == signature.npos) return {};
    auto name = signature.substr(begin + marker.size());
    name = name.substr(0, name.find_first_of(";]"));
    // 无对应枚举项的值通常被打印为 (Enum)123。
    if (name.starts_with('(') && !name.starts_with("(anonymous namespace)::")) return {};
    const auto scope = name.rfind("::");
    return scope == name.npos ? name : name.substr(scope + 2);
#else
    return {};
#endif
}
