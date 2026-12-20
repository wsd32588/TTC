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
    // 64 位寄存器
    Rax, Rcx, Rdx, Rsp, Rbp, Rdi, Rsi, R8, R9,
    // 32 位子寄存器（参数传递 int/float 必需）
    Eax, Ecx, Edx, Esp, Ebp, Edi, Esi, R8d, R9d,
    // 8 位低字节寄存器（参数传递 char/bool 必需）
    Al, Cl, Dl, Spl, Bpl, Dil, Sil, R8b, R9b,
};

[[nodiscard]] constexpr std::string_view reg_str(Reg r) noexcept {
    switch (r) {
        case Reg::Rax: return "rax"; case Reg::Eax: return "eax"; case Reg::Al:  return "al";
        case Reg::Rcx: return "rcx"; case Reg::Ecx: return "ecx"; case Reg::Cl:  return "cl";
        case Reg::Rdx: return "rdx"; case Reg::Edx: return "edx"; case Reg::Dl:  return "dl";
        case Reg::Rsp: return "rsp"; case Reg::Esp: return "esp"; case Reg::Spl: return "spl";
        case Reg::Rbp: return "rbp"; case Reg::Ebp: return "ebp"; case Reg::Bpl: return "bpl";
        case Reg::Rdi: return "rdi"; case Reg::Edi: return "edi"; case Reg::Dil: return "dil";
        case Reg::Rsi: return "rsi"; case Reg::Esi: return "esi"; case Reg::Sil: return "sil";
        case Reg::R8:  return "r8";  case Reg::R8d: return "r8d"; case Reg::R8b: return "r8b";
        case Reg::R9:  return "r9";  case Reg::R9d: return "r9d"; case Reg::R9b: return "r9b";
        default:       return "invalid";
    }
}

[[nodiscard]] constexpr std::size_t reg_size(Reg r) noexcept {
    switch (r) {
        case Reg::Al: case Reg::Cl: case Reg::Dl:
        case Reg::Spl: case Reg::Bpl: case Reg::Dil: case Reg::Sil:
        case Reg::R8b: case Reg::R9b:
            return 1;
        case Reg::Eax: case Reg::Ecx: case Reg::Edx:
        case Reg::Esp: case Reg::Ebp: case Reg::Edi: case Reg::Esi:
        case Reg::R8d: case Reg::R9d:
            return 4;
        case Reg::Rax: case Reg::Rcx: case Reg::Rdx:
        case Reg::Rsp: case Reg::Rbp: case Reg::Rdi: case Reg::Rsi:
        case Reg::R8: case Reg::R9:
            return 8;
        default:
            return 0;
    }
}

// 将任意寄存器转换为同一物理寄存器的指定字节宽度（1, 4, 8）
[[nodiscard]] constexpr Reg resize_reg(Reg r, std::size_t bytes) noexcept {
    // 先归一化到 64 位基寄存器
    Reg base = Reg::Invalid;
    switch (r) {
        case Reg::Rax: case Reg::Eax: case Reg::Al:  base = Reg::Rax; break;
        case Reg::Rcx: case Reg::Ecx: case Reg::Cl:  base = Reg::Rcx; break;
        case Reg::Rdx: case Reg::Edx: case Reg::Dl:  base = Reg::Rdx; break;
        case Reg::Rsp: case Reg::Esp: case Reg::Spl: base = Reg::Rsp; break;
        case Reg::Rbp: case Reg::Ebp: case Reg::Bpl: base = Reg::Rbp; break;
        case Reg::Rdi: case Reg::Edi: case Reg::Dil: base = Reg::Rdi; break;
        case Reg::Rsi: case Reg::Esi: case Reg::Sil: base = Reg::Rsi; break;
        case Reg::R8:  case Reg::R8d: case Reg::R8b: base = Reg::R8;  break;
        case Reg::R9:  case Reg::R9d: case Reg::R9b: base = Reg::R9;  break;
        default: return Reg::Invalid;
    }

    // 按目标字节数返回对应子寄存器
    if (bytes == 8) return base;
    if (bytes == 4) {
        switch (base) {
            case Reg::Rax: return Reg::Eax; case Reg::Rcx: return Reg::Ecx;
            case Reg::Rdx: return Reg::Edx; case Reg::Rsp: return Reg::Esp;
            case Reg::Rbp: return Reg::Ebp; case Reg::Rdi: return Reg::Edi;
            case Reg::Rsi: return Reg::Esi; case Reg::R8:  return Reg::R8d;
            case Reg::R9:  return Reg::R9d; default:       return Reg::Invalid;
        }
    }
    if (bytes == 1) {
        switch (base) {
            case Reg::Rax: return Reg::Al;  case Reg::Rcx: return Reg::Cl;
            case Reg::Rdx: return Reg::Dl;  case Reg::Rsp: return Reg::Spl;
            case Reg::Rbp: return Reg::Bpl; case Reg::Rdi: return Reg::Dil;
            case Reg::Rsi: return Reg::Sil; case Reg::R8:  return Reg::R8b;
            case Reg::R9:  return Reg::R9b; default:       return Reg::Invalid;
        }
    }
    return Reg::Invalid;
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
#define TTC_INST_Pending(name)
#define INSTRUCTION(name, str, form) TTC_INST_##form(name)
#include "def/x86_64_instruction.def"
#undef INSTRUCTION
TTC_INST_MemReg(Mov)
TTC_INST_RegMem(Mov)
#undef TTC_INST_Pending
#undef TTC_INST_RegMem
#undef TTC_INST_MemReg
#undef TTC_INST_Shift
#undef TTC_INST_RegReg
#undef TTC_INST_Reg
#undef TTC_INST_None
};
static_assert(sizeof(MInst) == 16);
