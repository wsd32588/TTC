#pragma once

#include <cstdint>
#include <string_view>

enum class Language : std::uint8_t {
    C,
    CXX,
};

constexpr Language detect_language (
    std::string_view path
) noexcept{
    if (path.ends_with(".cpp") ||
        path.ends_with(".cc") ||
        path.ends_with(".cxx") ||
        path.ends_with(".C")) {
        return Language::CXX;
    }

    return Language::C;
}