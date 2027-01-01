/**
 * @file x86_64_registers.hpp
 * @brief x86-64 寄存器枚举、子寄存器换算与 GNU as 拼写。
 *
 * 只登记当前后端会用到的寄存器集合及其 64/32/8 位子寄存器。寄存器名直接作为
 * GNU as Intel 语法的汇编输出（如 "rax"、"r8d"），因此修改拼写会改变生成的
 * 汇编文本。
 *
 * @par 数据所有权
 * 全部是编译期常量和指向静态字符串字面量的 string_view，不分配也不持有运行
 * 时资源。MInst 与 Platform 按值保存 Reg。
 *
 * @par 与其他模块的关系
 * - x86_64_instruction.hpp：MInst 的 dst/src 使用 Reg，Shift 形式固定使用 Cl；
 *   reg_ptr_prefix 用 reg_size 选择 BYTE/WORD/DWORD/QWORD PTR 前缀。
 * - x86_64.cpp：emit 系列用 reg_str 拼装 Intel 语法；算术在 Rax/Rcx 上按 32/64
 *   位选择子寄存器，比较结果和逻辑非使用 Al，除法使用 Edx/Rdx。
 * - platform.hpp：arg_regs 与 return_reg 用 Reg 描述调用约定。
 *
 * @par 设计约束
 * - 没有 16 位子寄存器（ax 等）、Rbx 和 R10-R15；resize_reg 只接受 1、4、8
 *   字节宽度，其余返回 Invalid。
 * - 同一物理寄存器的三种宽度共用寄存器号，但写 32 位子寄存器会把 64 位寄存器
 *   的高 32 位清零，写 8 位子寄存器只修改低 8 位；需要零扩展或符号扩展时由
 *   后端显式发出 movzx/movsx，本文件不自动插入。
 * - 映射由显式 switch 完成，不依赖枚举值的先后次序或子寄存器编号。
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

/// x86-64 寄存器编号；Invalid 为哨兵，其余按 64/32/8 位分组登记。
enum class Reg : std::uint8_t {
    Invalid = 0, ///< 无效哨兵（Reg{} 即 Invalid）；MInst 的 dst/src 默认使用它，reg_str 返回 "invalid"，reg_size 返回 0。
    // 64 位寄存器：MInst 操作数的完整宽度。
    Rax, Rcx, Rdx, Rsp, Rbp, Rdi, Rsi, R8, R9,
    // 32 位子寄存器：写 32 位寄存器会把同一物理寄存器的高 32 位清零。
    Eax, Ecx, Edx, Esp, Ebp, Edi, Esi, R8d, R9d,
    // 8 位低字节寄存器：字节级运算需要，将来按 ABI 传递 char/bool 时也依赖低字节访问。
    Al, Cl, Dl, Spl, Bpl, Dil, Sil, R8b, R9b,
};

/// 返回 GNU as Intel 语法中的寄存器拼写；Invalid 或未知值返回 "invalid"，
/// 调用方不得把该结果当作合法操作数。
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

/// 返回寄存器的字节宽度（1、4 或 8）；Invalid 或未知值返回 0。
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

/**
 * @brief 将任意寄存器转换为同一物理寄存器的指定字节宽度（1、4、8）。
 *
 * @param r 任意已登记的寄存器；Invalid 或未知值得到 Invalid。
 * @param bytes 目标宽度，只支持 1、4、8。
 * @return 同一物理寄存器的目标宽度名字；bytes 不支持（包括 16 位所需的 2）或 r
 *         无效时返回 Invalid。
 * @pre bytes 为 1、4、8 之一。
 * @post 不修改状态；同一物理寄存器的 64/32/8 位别名之间可以往返转换。
 * @par Algorithm
 * 先用 switch 归一化到 64 位基寄存器，再按 bytes 查该基寄存器的 32 位或 8 位别名。
 * @note 没有 16 位子寄存器；写入 32 位子寄存器会清零对应 64 位寄存器的高 32 位，
 *       写入 8 位子寄存器只修改低 8 位，扩展由调用方显式使用 movzx/movsx。
 * @par Complexity O(1)。
 */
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
