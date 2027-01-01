/**
 * @file target.hpp
 * @brief 目标 C 布局探测器生成的特性表与类型别名入口。
 *
 * 本文件不自行测量目标：它用 X-macro 展开构建目录中的
 * platform/target_features.def 和 platform/target_alias.def。生成器
 * （cmake/platform/GenerateLayout.cmake）使用 TTC_LAYOUT_COMPILER 与
 * TTC_LAYOUT_FLAGS 指定的目标 C 编译器编译探测模板，只编译到汇编并提取
 * sizeof、_Alignof（含 max_align_t）、_Generic、__CHAR_BIT__、
 * __BIGGEST_ALIGNMENT__ 和字节序宏的结果；因此这些常量描述的是目标 C ABI，
 * 而不是编译 TTC 本身的宿主 C++ 编译器。
 *
 * @par 数据所有权
 * 生成值展开为 platform 命名空间中的 inline constexpr 常量，没有运行时所有者；
 * 生成文件位于构建目录的 generated/platform/ 下，不在源码树中。
 *
 * @par 与其他模块的关系
 * - 使用方需链接 CMake 的 ttc_layout 接口目标：它把 generated 目录加入包含路径，
 *   并保证生成文件先于编译产生；缺少生成文件时直接包含本头文件会编译失败。
 * - platform/target_layout.def 另由 type_info.hpp 展开为 kTypeInfo；本文件只提供
 *   字节序、指针、对齐等特性以及 C typedef 别名。
 * - ast/builtin_type.def 是 TypeId 顺序的唯一来源；布局生成器读取同一份清单，
 *   因此布局行与内置类型按同一顺序对应，别名也指向原生 BuiltinType。
 *
 * @par 设计约束
 * - 特性名和单位由生成文件决定：bits_per_byte、pointer_size、pointer_alignment、
 *   pointer_bits、max_fundamental_alignment、biggest_alignment；大小和对齐以目标
 *   字节为单位，位宽以位为单位。
 * - 字节序只接受探测结果 Little、Big、Pdp 三种。
 * - 当前生产代码只读取 platform::bits_per_byte（Parser 字面量选型、求值与整数
 *   降级）；其余特性、别名和字节序常量目前主要供测试及后续目标布局功能使用。
 * - TTC_TYPE_ALIAS 的 spelling 只用于表文件的可读性，不参与展开；别名与
 *   原生 BuiltinType 共享同一个 TypeId，不创建新类型，也不改变 Parser 接受的
 *   语法或名字在 C 源码中的作用域可见性。
 */
#pragma once

// 在仓库根目录执行 cmake --build build --target show_platform 查看当前目标的三张表。
#include "ast/id.hpp"

#include <cstddef>
#include <cstdint>

namespace platform {
/// 目标 C 的字节序；Little、Big、Pdp 分别对应 __BYTE_ORDER__ 的小端、大端和
/// PDP 端序（中间端）探测结果。
enum class ByteOrder : std::uint8_t { Little, Big, Pdp };

// 生成表把探测结果展开到 platform 命名空间：
// - target_features.def 的 TTC_BYTE_ORDER(order) 定义 byte_order；
// - TTC_TARGET_FEATURE(name, value) 定义同名的 std::size_t 常量。
// 两个宏只在展开期间存在，随后 #undef，避免泄漏给包含者。
#define TTC_BYTE_ORDER(order) inline constexpr ByteOrder byte_order = ByteOrder::order;
#define TTC_TARGET_FEATURE(name, value) inline constexpr std::size_t name = value;
#include "platform/target_features.def"
#undef TTC_TARGET_FEATURE
#undef TTC_BYTE_ORDER

// 别名复用原生 TypeId。名字是否在 C 源码的当前作用域可见，由前端处理。
// 生成表的每行是 TTC_TYPE_ALIAS(C typedef 拼写, TTC 别名, 原生 BuiltinType 枚举名)；
// 拼写参数只说明来源，展开时由 id 和 native 生成常量。
#define TTC_TYPE_ALIAS(spelling, id, native) \
    inline constexpr TypeId id{static_cast<std::uint32_t>(ast::BuiltinType::native)};
#include "platform/target_alias.def"
#undef TTC_TYPE_ALIAS
} // namespace platform
