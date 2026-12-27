#pragma once

#include "platform/x86_64_registers.hpp"
#include "ir/id.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

enum class Opcode : std::uint8_t {
#define INSTRUCTION(name, str, form) name,
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
};

[[nodiscard]] constexpr std::string_view opcode_spelling(Opcode op) noexcept {
    constexpr std::string_view kSpellings[] = {
#define INSTRUCTION(name, str, form) str,
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
    };
    const auto idx = static_cast<std::size_t>(op);
    return idx < std::size(kSpellings) ? kSpellings[idx] : std::string_view{};
}

[[nodiscard]] constexpr std::string_view ptr_prefix_by_size(std::size_t bytes) noexcept {
    switch (bytes) {
        case 1:  return "BYTE PTR ";
        case 2:  return "WORD PTR ";
        case 4:  return "DWORD PTR ";
        case 8:  return "QWORD PTR ";
        default: return ""; // 0 或未知大小
    }
}

[[nodiscard]] constexpr std::string_view reg_ptr_prefix(Reg r) noexcept {
    return ptr_prefix_by_size(reg_size(r));
}

enum class OperandMode : std::uint8_t {
    None,   // ret, cdq
    Reg,    // push rax, pop rax, neg eax, idiv ecx
    RegReg, // mov eax, ecx（Intel 语法，目标在前）
    ImmReg, // mov eax, 14
    RegMem, // mov rax, [rbp - 8]
    MemReg, // mov [rbp - 8], rax
    Label , // jmp .Lf_0
};

struct MInst {
    Opcode op = Opcode::Ret;
    OperandMode mode = OperandMode::None;
    Reg dst = Reg::Invalid;
    Reg src = Reg::Invalid;
    std::int32_t reserved = 0;
    std::int64_t imm = 0;

    // 工厂只构造一条指令。形参按 Intel 语法排列，目标寄存器在前。
    [[nodiscard]] static constexpr MInst Mov(Reg dst, std::int64_t imm) noexcept {
        return {.op = Opcode::Mov, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }
    static constexpr MInst Sub(
        Reg dst,
        std::int32_t imm
    ) noexcept {
        return {.op = Opcode::Sub, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }

    // 例如 INSTRUCTION(Add, "add", RegReg) 生成 MInst::Add(Reg dst, Reg src)。
#define TTC_INST_None(name)                                                         \
    [[nodiscard]] static constexpr MInst name() noexcept {                          \
        return {.op = Opcode::name, .mode = OperandMode::None};                     \
    }
#define TTC_INST_Reg(name)                                                          \
    [[nodiscard]] static constexpr MInst name(Reg reg) noexcept {                   \
        return {.op = Opcode::name, .mode = OperandMode::Reg, .dst = reg};          \
    }
#define TTC_INST_RegReg(name)                                                       \
    [[nodiscard]] static constexpr MInst name(Reg dst, Reg src) noexcept {          \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                    \
                .dst = dst, .src = src};                                            \
    }
#define TTC_INST_Shift(name)                                                        \
    [[nodiscard]] static constexpr MInst name(Reg dst) noexcept {                   \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                    \
                .dst = dst, .src = Reg::Cl};                                        \
    }
#define TTC_INST_RegMem(name)                                                       \
    [[nodiscard]] static constexpr MInst name(                                      \
        Reg dst, Reg base, std::int32_t displacement) noexcept {                    \
        return {.op = Opcode::name, .mode = OperandMode::RegMem,                    \
                .dst = dst, .src = base, .reserved = displacement};                 \
    }
#define TTC_INST_MemReg(name)                                                       \
    [[nodiscard]] static constexpr MInst name(                                      \
        Reg base, std::int32_t displacement, Reg src) noexcept {                    \
        return {.op = Opcode::name, .mode = OperandMode::MemReg,                    \
                .dst = base, .src = src, .reserved = displacement};                 \
    }
#define TTC_INST_Label(name)                            \
    static constexpr MInst name(LabelId id) noexcept {  \
        return {.op = Opcode::name,                     \
                .mode = OperandMode::Label,             \
                .imm = id.index};                       \
    }
#define TTC_INST_Pending(name)
#define INSTRUCTION(name, str, form) TTC_INST_##form(name)
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
TTC_INST_MemReg(Mov)
TTC_INST_RegMem(Mov)
#undef TTC_INST_Pending
#undef TTC_INST_Label
#undef TTC_INST_RegMem
#undef TTC_INST_MemReg
#undef TTC_INST_Shift
#undef TTC_INST_RegReg
#undef TTC_INST_Reg
#undef TTC_INST_None
};
static_assert(sizeof(MInst) == 16);
