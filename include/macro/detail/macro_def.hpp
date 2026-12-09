#pragma once

#include "preprocessor/pp_token.hpp"

#include <cstdint>
#include <span>
#include <string_view>

enum class BuiltinMacro : std::uint8_t {
    None = 0,
#define BUILTIN_MACRO(name, spelling) name,
#include "def/builtin_macros.def"
#undef BUILTIN_MACRO
};

struct MacroDef {
    std::string_view name;
    BuiltinMacro builtin{BuiltinMacro::None};
    bool is_function_like{false};
    std::span<const std::string_view> params{}; // 函数式宏形参列表（Arena 分配）
    std::span<const PPToken> body{};           // 对象/函数宏替换体（Arena 分配）
};
