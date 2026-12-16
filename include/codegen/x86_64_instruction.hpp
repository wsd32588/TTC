#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

enum class Opcode : std::uint8_t {
#define INSTRUCTION(name, str, form) name,
#include "def/x86_64_instruction.def"
#undef INSTRUCTION
};

[[nodiscard]] constexpr std::string_view opcode_spelling(Opcode op) noexcept {
    constexpr std::string_view kSpellings[] = {
#define INSTRUCTION(name, str, form) str,
#include "def/x86_64_instruction.def"
#undef INSTRUCTION
    };
    const auto idx = static_cast<std::size_t>(op);
    return idx < std::size(kSpellings) ? kSpellings[idx] : std::string_view{};
}

enum class Reg : std::uint8_t {
    Invalid = 0,
    Eax,
    Ecx,
    Edx,
    Rax,
    Rcx,
    Rdx,
    Rsp,
    Rbp,
    Al,
    Cl,
};

[[nodiscard]] constexpr std::string_view reg_str(Reg r) noexcept {
    switch (r) {
        case Reg::Eax: return "eax";
        case Reg::Ecx: return "ecx";
        case Reg::Edx: return "edx";
        case Reg::Rax: return "rax";
        case Reg::Rcx: return "rcx";
        case Reg::Rdx: return "rdx";
        case Reg::Rsp: return "rsp";
        case Reg::Rbp: return "rbp";
        case Reg::Al:  return "al";
        case Reg::Cl:  return "cl";
        default:       return "invalid";
    }
}

enum class OperandMode : std::uint8_t {
    None,   // ret, cdq
    Reg,    // push rax, pop rax, neg eax, idiv ecx
    RegReg, // mov eax, ecx（Intel 语法，目标在前）
    ImmReg, // mov eax, 14
};

struct MInst {
    Opcode op = Opcode::Ret;
    OperandMode mode = OperandMode::None;
    Reg dst = Reg::Invalid;
    Reg src = Reg::Invalid;
    std::uint32_t reserved = 0;
    std::int64_t imm = 0;

    // 工厂只构造一条指令。形参按 Intel 语法排列，目标寄存器在前。
    [[nodiscard]] static constexpr MInst Mov(Reg dst, std::int64_t imm) noexcept {
        return {.op = Opcode::Mov, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }

    // 例如 INSTRUCTION(Add, "add", RegReg) 生成 MInst::Add(Reg dst, Reg src)。
#define TTC_INST_None(name)                                                        \
    [[nodiscard]] static constexpr MInst name() noexcept {                        \
        return {.op = Opcode::name, .mode = OperandMode::None};                   \
    }
#define TTC_INST_Reg(name)                                                         \
    [[nodiscard]] static constexpr MInst name(Reg reg) noexcept {                 \
        return {.op = Opcode::name, .mode = OperandMode::Reg, .dst = reg};        \
    }
#define TTC_INST_RegReg(name)                                                      \
    [[nodiscard]] static constexpr MInst name(Reg dst, Reg src) noexcept {        \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                  \
                .dst = dst, .src = src};                                          \
    }
#define TTC_INST_Shift(name)                                                       \
    [[nodiscard]] static constexpr MInst name(Reg dst) noexcept {                 \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                  \
                .dst = dst, .src = Reg::Cl};                                      \
    }
#define TTC_INST_Pending(name)
#define INSTRUCTION(name, str, form) TTC_INST_##form(name)
#include "def/x86_64_instruction.def"
#undef INSTRUCTION
#undef TTC_INST_Pending
#undef TTC_INST_Shift
#undef TTC_INST_RegReg
#undef TTC_INST_Reg
#undef TTC_INST_None
};
static_assert(sizeof(MInst) == 16);
