/**
 * @file ascii.hpp
 * @brief 不依赖 locale 的 ASCII 大小写工具。
 *
 * @par 设计约束
 * 只处理 ASCII 字母；非 ASCII 字节和标点保持原值，不进行 Unicode 折叠。
 */

#pragma once

#include <cstddef>
#include <string_view>

namespace ascii {

/**
 * @brief 把 ASCII 大写字母转为小写；其余字节原样返回。
 * @param c 单个字节。
 */
[[nodiscard]] constexpr char to_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c + ('a' - 'A'));
    }
    return c;
}

/**
 * @brief ASCII 忽略大小写比较两个 string_view。
 * @return 长度不同或任一位置经 to_lower 后不同则返回 false。
 * @note 只做逐字节 ASCII 比较，不处理 locale/Unicode；参数借用调用方数据。
 */
[[nodiscard]] constexpr bool iequals(std::string_view lhs, std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (to_lower(lhs[i]) != to_lower(rhs[i])) return false;
    }
    return true;
}

} // namespace ascii
