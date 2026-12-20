#pragma once

#include "platform/x86_64_registers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

enum class CallingConvention : std::uint8_t {
    SystemV,
    Win64,
};

struct Platform {
    CallingConvention convention;
    std::size_t stack_alignment;
    std::size_t shadow_space;
    std::size_t red_zone_size;

    std::size_t max_reg_args;
    std::array<Reg, 6> arg_regs;
    Reg return_reg;

    bool has_gnu_stack_note;
};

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

#if defined(_WIN32)
inline constexpr auto& kDefaultPlatform = kWindowsX64;
#else
inline constexpr auto& kDefaultPlatform = kLinuxX64;
#endif
