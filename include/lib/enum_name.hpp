/**
 * @file enum_name.hpp
 * @brief 编译期从 __PRETTY_FUNCTION__ 提取枚举项名字的调试辅助。
 *
 * @par 与其他模块的关系
 * 有 .def 表的枚举由各模块运行期 enum_name(E) 查询；本文件只处理没有 .def
 * 的枚举常量，名称来自宿主编译器生成的 pretty function 字面量。
 *
 * @par 设计约束
 * 依赖 GNU/Clang 的 __PRETTY_FUNCTION__ 文本格式；其他编译器返回空视图。
 * 这不是通用的运行期反射，不能用于任何依赖编译器的语义逻辑。
 */

#pragma once

#include <string_view>
#include <type_traits>

/// 通过编译期枚举常量值提取其短名称；未知值或非 GNU/Clang 编译器返回空视图。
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
