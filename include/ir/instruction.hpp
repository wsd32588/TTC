#pragma once

#include "operand.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

enum class IROpcode : std::int8_t {
#define IROPCODE(name, ...) name,
#include "def/ir_instruction.def"
#undef IROPCODE
};

constexpr std::string_view enum_name(IROpcode op) noexcept {
    switch (op) {
#define IROPCODE(name, ...) case IROpcode::name: return #name;
#include "def/ir_instruction.def"
#undef IROPCODE
    }
    return "Unknown";
}

// 同一种操作码的所有指令共享一条记录。
struct IROpcodeInfo {
    std::string_view spelling;
    std::uint8_t operand_count;
    bool has_result;
    bool commutative;
    bool terminator;
};

inline constexpr IROpcodeInfo kIROpcodeTable[] = {
#define IROPCODE(name, str, count, result, commutes, terminates) \
    {#str, count, result, commutes, terminates},
#include "def/ir_instruction.def"
#undef IROPCODE
};

[[nodiscard]] constexpr const IROpcodeInfo* ir_opcode_info(IROpcode op) noexcept {
    if (op == IROpcode::InValid) {
        return nullptr;
    }
    const auto index = static_cast<std::size_t>(op);
    return index < std::size(kIROpcodeTable) ? &kIROpcodeTable[index] : nullptr;
}

// 记录整数提升和通常算术转换后的结果类型，操作数和栈槽仍可用 64 位保存。
enum class IRIntType : std::uint8_t { I64, U64, I32, U32 };

struct IRInst {
    IROpcode op;
    OperandKind lhs_kind;
    OperandKind rhs_kind;
    IRIntType int_type;

    PackedData lhs;
    PackedData rhs;
};
static_assert(sizeof(IRInst) == 12);
