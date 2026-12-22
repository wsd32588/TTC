#pragma once

#include <cstddef>
#include <string_view>

namespace ascii {

// 只转换 ASCII 大写字母，标点和非 ASCII 字节保持原值。
[[nodiscard]] constexpr char to_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c + ('a' - 'A'));
    }
    return c;
}

[[nodiscard]] constexpr bool iequals(std::string_view lhs, std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) return false;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        if (to_lower(lhs[i]) != to_lower(rhs[i])) return false;
    }
    return true;
}

} // namespace ascii
