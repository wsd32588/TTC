#pragma once

// 在仓库根目录执行 cmake --build build --target show_platform 查看当前目标的三张表。
#include "ast/id.hpp"

#include <cstddef>
#include <cstdint>

namespace platform {
enum class ByteOrder : std::uint8_t { Little, Big, Pdp };

#define TTC_BYTE_ORDER(order) inline constexpr ByteOrder byte_order = ByteOrder::order;
#define TTC_TARGET_FEATURE(name, value) inline constexpr std::size_t name = value;
#include "platform/target_features.def"
#undef TTC_TARGET_FEATURE
#undef TTC_BYTE_ORDER

// 别名复用原生 TypeId。名字是否在 C 源码的当前作用域可见，由前端处理。
#define TTC_TYPE_ALIAS(spelling, id, native) \
    inline constexpr TypeId id{static_cast<std::uint32_t>(ast::BuiltinType::native)};
#include "platform/target_alias.def"
#undef TTC_TYPE_ALIAS
} // namespace platform
