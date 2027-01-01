/**
 * @file platform.hpp
 * @brief x86-64 调用约定的编译期常量表与默认平台选择。
 *
 * Platform 记录 TTC 的 x86-64 后端写死的一组 System V / Win64 ABI 参数：整数
 * 参数寄存器、返回值寄存器、栈对齐、shadow space、red zone 和 GNU-stack
 * 说明。这里的值由 TTC 自身源码和构建 TTC 时的宿主预处理器宏 _WIN32 决定，
 * 不是由目标 C 编译器探测出来的；目标类型布局与别名见 target.hpp。
 *
 * @par 数据所有权
 * 全部为 inline constexpr 常量，没有运行时所有权；arg_regs 内嵌在 Platform 中。
 *
 * @par 与其他模块的关系
 * - x86_64.cpp：读取 stack_alignment 布置栈帧，读取 max_reg_args 和前
 *   max_reg_args 个 arg_regs 保存整数参数；参数多于 max_reg_args 时返回
 *   operation_not_supported。
 * - target.hpp / type_info.hpp：提供目标类型的大小、对齐和符号性；类型布局与
 *   调用约定是两套独立的数据。
 *
 * @par 设计约束
 * - arg_regs 固定为 6 项；只有下标小于 max_reg_args 的项有效，其余保持
 *   Reg::Invalid。Windows x64 只初始化前 4 项，不能越过 max_reg_args 访问。
 * - 当前后端只读取 stack_alignment、max_reg_args 和 arg_regs。convention、
 *   shadow_space、red_zone_size、return_reg、has_gnu_stack_note 已登记但尚未被
 *   代码生成读取；例如 .note.GNU-stack 目前总是输出，并不检查 has_gnu_stack_note。
 * - kDefaultPlatform 由构建 TTC 时的宿主宏 _WIN32 选择，与 TTC_LAYOUT_COMPILER
 *   探测的目标无关；交叉编译时应同时核对调用约定和生成表是否匹配。
 */
#pragma once

#include "platform/x86_64_registers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

/// 目标函数的调用约定；当前只登记 x86-64 相关的两种。
enum class CallingConvention : std::uint8_t {
    SystemV, ///< Linux/ELF x86-64 System V ABI。
    Win64,   ///< Windows x64 ABI（Microsoft x64 calling convention）。
};

/// 一组 x86-64 调用约定参数；kLinuxX64 与 kWindowsX64 是当前两个实例。
struct Platform {
    CallingConvention convention; ///< 调用约定标识；当前代码生成不读取该字段。
    std::size_t stack_alignment; ///< 栈帧对齐要求（字节）；x86-64 两种约定均为 16。
    std::size_t shadow_space; ///< Win64 调用方预留的 shadow/home space 字节数；System V 为 0。
    std::size_t red_zone_size; ///< System V 叶函数可用的 red zone 字节数；Win64 为 0。

    std::size_t max_reg_args; ///< 经 arg_regs 传递的整数参数个数上限；超出部分当前后端直接拒绝。
    std::array<Reg, 6> arg_regs; ///< 整数参数寄存器按参数序号排列；只有前 max_reg_args 项有效。
    Reg return_reg; ///< 整数返回值寄存器；当前代码生成固定使用 Rax，不读取该字段。

    bool has_gnu_stack_note; ///< 目标是否应携带 GNU-stack 标记；当前后端尚未读取该字段。
};

/// Linux x86-64 System V ABI：6 个整数参数寄存器，Rax 返回，16 字节栈对齐，128 字节 red zone。
inline constexpr Platform kLinuxX64{
    .convention = CallingConvention::SystemV,
    .stack_alignment = 16,
    .shadow_space = 0,
    .red_zone_size = 128,
    .max_reg_args = 6,
    .arg_regs = {
        Reg::Rdi, Reg::Rsi, Reg::Rdx,
        Reg::Rcx, Reg::R8, Reg::R9
    },
    .return_reg = Reg::Rax,
    .has_gnu_stack_note = true,
};

/// Windows x64 ABI：4 个整数参数寄存器（Rcx、Rdx、R8、R9），Rax 返回，32 字节 shadow space，无 red zone。
inline constexpr Platform kWindowsX64{
    .convention = CallingConvention::Win64,
    .stack_alignment = 16,
    .shadow_space = 32,
    .red_zone_size = 0,
    .max_reg_args = 4,
    .arg_regs = {
        Reg::Rcx, Reg::Rdx, Reg::R8, Reg::R9
    },
    .return_reg = Reg::Rax,
    .has_gnu_stack_note = false,
};

/// 当前平台常量；由构建 TTC 时的宿主预处理器宏 _WIN32 选择，而不是目标探测结果。
#if defined(_WIN32)
inline constexpr auto& kDefaultPlatform = kWindowsX64;
#else
inline constexpr auto& kDefaultPlatform = kLinuxX64;
#endif
