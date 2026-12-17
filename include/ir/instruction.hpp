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

struct IRInst {
    IROpcode op;
    OperandKind lhs_kind;
    OperandKind rhs_kind;
    std::uint8_t flags;

    PackedData lhs;
    PackedData rhs;
};
static_assert(sizeof(IRInst) == 12);
