/**
 * @file x86_64_instruction.hpp
 * @brief 目标指令的最小表示（Opcode/MInst）及其 GNU as Intel 语法工厂。
 *
 * 文件通过 X-macro 表 x86_64_instruction.def 同时生成 Opcode 枚举、汇编拼写
 * 表和 MInst 工厂。MInst 是已经选定寄存器/立即数/标签的目标指令，只负责保存
 * 一条指令的字段，由 x86_64.cpp 的 emit() 打印；它不参与指令选择。
 *
 * @par 数据所有权
 * 每个 MInst 是 16 字节的纯值对象，不拥有内存，也不引用 IR 操作数：标签只
 * 保存 LabelId 的下标，立即数保存为 int64_t，内存位移保存为 int32_t。Opcode
 * 拼写表和工厂都是静态/编译期结构，没有动态存储。
 *
 * @par 与其他模块的关系
 * 上接 x86_64.cpp：IRInst 经 emit_inst 选择 Opcode 与 Reg 后构造 MInst；本
 * 文件不读取 IR。下接 platform/x86_64_registers.hpp 的寄存器标识和 GNU as
 * 的 Intel 语法拼写。Opcode 与拼写由 .def 表一一对应，标签下标来自
 * IRFunction 的 LabelId。
 *
 * @par 设计约束
 * - 一条 MInst 只表达当前发射所需的固定形状，没有通用操作数容器；字段按
 *   OperandMode 复用，新增形状要同时修改枚举、工厂和 emit() 的打印逻辑。
 * - .def 表被多处 #include，表内顺序就是 Opcode 数值和拼写数组下标；增删条目
 *   必须保持 .def 与使用它的宏一致。Pending 只保留操作码和拼写，不生成工厂。
 * - Reg 只是寄存器标识，宽度由 reg_size() 决定；本文件不检查寄存器宽度与
 *   操作数形式是否匹配，正确性由 x86_64.cpp 的发射逻辑保证。
 */

#pragma once

#include "platform/x86_64_registers.hpp"
#include "ir/id.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

/// 目标操作码；数值顺序与 x86_64_instruction.def 中的 INSTRUCTION 行一一对应。
enum class Opcode : std::uint8_t {
#define INSTRUCTION(name, str, form) name,
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
};

/// 返回操作码在 GNU as Intel 语法中的拼写；越界或无效操作码返回空字符串。
[[nodiscard]] constexpr std::string_view opcode_spelling(Opcode op) noexcept {
    constexpr std::string_view kSpellings[] = {
#define INSTRUCTION(name, str, form) str,
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
    };
    const auto idx = static_cast<std::size_t>(op);
    return idx < std::size(kSpellings) ? kSpellings[idx] : std::string_view{};
}

/// 按访问字节数返回 Intel 语法的内存大小前缀；0 或未知大小返回空字符串。
[[nodiscard]] constexpr std::string_view ptr_prefix_by_size(std::size_t bytes) noexcept {
    switch (bytes) {
        case 1:  return "BYTE PTR ";
        case 2:  return "WORD PTR ";
        case 4:  return "DWORD PTR ";
        case 8:  return "QWORD PTR ";
        default: return ""; // 0 或未知大小
    }
}

/// 按寄存器宽度选择内存操作数前缀；例如 eax 对应 "DWORD PTR "。
[[nodiscard]] constexpr std::string_view reg_ptr_prefix(Reg r) noexcept {
    return ptr_prefix_by_size(reg_size(r));
}

/**
 * @brief MInst 的操作数形状标签，决定工厂填写哪些字段以及 emit() 如何打印。
 */
enum class OperandMode : std::uint8_t {
    None,   ///< 无操作数：ret、cdq/cqo/cdqe、leave 等。
    Reg,    ///< 单寄存器：push/pop、neg/not、div/idiv、setcc 等。
    RegReg, ///< 双寄存器：Intel 语法目标在前，如 mov eax, ecx。
    ImmReg, ///< 目标寄存器与立即数，如 mov eax, 14。
    RegMem, ///< 目标寄存器与基址+位移内存，如 mov rax, [rbp - 8]。
    MemReg, ///< 基址+位移内存与源寄存器，如 mov [rbp - 8], rax。
    Label , ///< 单个标签：jmp/je/jne，标签下标存于 imm。
};

/**
 * @brief 一条已选定的 x86-64 汇编指令，字段含义由 mode 决定。
 *
 * @par 字段复用
 * - dst/src：寄存器操作数。RegMem 中 dst 是目的寄存器、src 是基址；MemReg 中
 *   dst 是基址、src 是源寄存器。
 * - reserved：RegMem/MemReg 的位移（当前基址固定为 rbp），其他模式为 0。
 * - imm：ImmReg 的立即数，或 Label 模式的标签下标；其他模式未使用。
 *
 * @par 布局
 * 默认初始化保证未使用字段为 0/Invalid；sizeof(MInst)==16 由文件末尾的
 * static_assert 固定，字段增删或类型变化需要同步确认该断言。
 */
struct MInst {
    Opcode op = Opcode::Ret;                ///< 要发射的操作码。
    OperandMode mode = OperandMode::None;   ///< 操作数形状。
    Reg dst = Reg::Invalid;                 ///< 目标寄存器；MemReg 中为基址寄存器。
    Reg src = Reg::Invalid;                 ///< 源寄存器；RegMem 中为基址寄存器。
    std::int32_t reserved = 0;              ///< 内存操作数的位移（当前基址为 rbp）。
    std::int64_t imm = 0;                   ///< 立即数，或 Label 模式的标签下标。

    // 工厂只构造一条指令。形参按 Intel 语法排列，目标寄存器在前；
    // 内存形式的位移放在两个寄存器之间：RegMem(dst, base, disp)、MemReg(base, disp, src)。
    /// 构造 `mov dst, imm`；立即数按 64 位有符号十进制打印，保留完整位模式。
    [[nodiscard]] static constexpr MInst Mov(Reg dst, std::int64_t imm) noexcept {
        return {.op = Opcode::Mov, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }
    /// 构造 `sub dst, imm`；当前由 emit_prologue 用于从 rsp 减去帧大小。
    static constexpr MInst Sub(
        Reg dst,
        std::int32_t imm
    ) noexcept {
        return {.op = Opcode::Sub, .mode = OperandMode::ImmReg, .dst = dst, .imm = imm};
    }

    // 例如 INSTRUCTION(Add, "add", RegReg) 生成 MInst::Add(Reg dst, Reg src)。
    // 以下宏按 .def 的 form 列生成对应工厂；宏体保持单条 return 语句，保证 constexpr。
    // 无操作数：Ret()、Cdq() 等。
#define TTC_INST_None(name)                                                         \
    [[nodiscard]] static constexpr MInst name() noexcept {                          \
        return {.op = Opcode::name, .mode = OperandMode::None};                     \
    }
    // 单寄存器：Push(Reg::Rbp)、Idiv(rhs)、Sete(Reg::Al) 等。
#define TTC_INST_Reg(name)                                                          \
    [[nodiscard]] static constexpr MInst name(Reg reg) noexcept {                   \
        return {.op = Opcode::name, .mode = OperandMode::Reg, .dst = reg};          \
    }
    // 双寄存器：Mov(dst, src)、Add(dst, src)、Cmp(dst, src) 等。
#define TTC_INST_RegReg(name)                                                       \
    [[nodiscard]] static constexpr MInst name(Reg dst, Reg src) noexcept {          \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                    \
                .dst = dst, .src = src};                                            \
    }
    // 移位：x86 移位量固定在 cl，因此只接收目标寄存器，src 固定为 Reg::Cl。
#define TTC_INST_Shift(name)                                                        \
    [[nodiscard]] static constexpr MInst name(Reg dst) noexcept {                   \
        return {.op = Opcode::name, .mode = OperandMode::RegReg,                    \
                .dst = dst, .src = Reg::Cl};                                        \
    }
    // 读内存：dst <- [base + displacement]，例如 Mov(Rax, Rbp, -8)。
#define TTC_INST_RegMem(name)                                                       \
    [[nodiscard]] static constexpr MInst name(                                      \
        Reg dst, Reg base, std::int32_t displacement) noexcept {                    \
        return {.op = Opcode::name, .mode = OperandMode::RegMem,                    \
                .dst = dst, .src = base, .reserved = displacement};                 \
    }
    // 写内存：[base + displacement] <- src，例如 Mov(Rbp, -8, Rax)。
#define TTC_INST_MemReg(name)                                                       \
    [[nodiscard]] static constexpr MInst name(                                      \
        Reg base, std::int32_t displacement, Reg src) noexcept {                    \
        return {.op = Opcode::name, .mode = OperandMode::MemReg,                    \
                .dst = base, .src = src, .reserved = displacement};                 \
    }
    // 标签分支：标签下标存入 imm，emit() 拼成 .L<函数名>_<下标>。
#define TTC_INST_Label(name)                            \
    static constexpr MInst name(LabelId id) noexcept {  \
        return {.op = Opcode::name,                     \
                .mode = OperandMode::Label,             \
                .imm = id.index};                       \
    }
    // Pending 操作码只登记名称和拼写，不生成工厂；Lea/Call 需要操作数形状补充。
#define TTC_INST_Pending(name)
#define INSTRUCTION(name, str, form) TTC_INST_##form(name)
#include "codegen/x86_64_instruction.def"
#undef INSTRUCTION
// Mov 的 RegReg 工厂来自 .def 表；这里再补充 RegMem/MemReg 两种内存形式。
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
// 固定 16 字节布局；新增字段或改变字段类型时需重新确认这个断言。
static_assert(sizeof(MInst) == 16);
