#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

enum class Opcode : std::uint8_t {
#define INSTRUCTION(name, str) name,
#include "def/x86_64_instruction.def"
#undef INSTRUCTION
};

[[nodiscard]] constexpr std::string_view opcode_spelling(Opcode op) noexcept {
    constexpr std::string_view kSpellings[] = {
#define INSTRUCTION(name, str) str,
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

    [[nodiscard]] static constexpr MInst nullary(Opcode op) noexcept {
        return MInst{.op = op, .mode = OperandMode::None};
    }

    [[nodiscard]] static constexpr MInst unary(Opcode op, Reg reg) noexcept {
        return MInst{.op = op, .mode = OperandMode::Reg, .dst = reg};
    }

    [[nodiscard]] static constexpr MInst reg_reg(Opcode op, Reg dst, Reg src) noexcept {
        return MInst{.op = op, .mode = OperandMode::RegReg, .dst = dst, .src = src};
    }

    [[nodiscard]] static constexpr MInst imm_reg(Opcode op, std::int64_t imm, Reg dst) noexcept {
        return MInst{.op = op, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }
};
static_assert(sizeof(MInst) == 16);
