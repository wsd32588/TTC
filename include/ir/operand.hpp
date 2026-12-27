#pragma once

#include <cstdint>
#include "lib/integer_value.hpp"
#include "id.hpp"

enum class OperandKind : std::int8_t {
    Invalid,
#define OPERAND(Name, Wide, Packed, member) Name,
#include "def/operand_kind.def"
#undef OPERAND
    Constant, // 压缩后的大整数通过 PackedData::constant 引用常量池。
};

struct Operand {
    union {
#define OPERAND(Name, Wide, Packed, member) Wide member;
#include "def/operand_kind.def"
#undef OPERAND
    };

    OperandKind kind;
};

[[nodiscard]] constexpr Operand immediate(IntegerValue value) noexcept {
    return {.imm = value, .kind = OperandKind::Immediate};
}

[[nodiscard]] constexpr Operand result_of(InstId id) noexcept {
    return {.result = id, .kind = OperandKind::Result};
}

[[nodiscard]] constexpr Operand slot_of(SlotId id) noexcept {
    return {.slot = id, .kind = OperandKind::Slot};
}

[[nodiscard]] constexpr Operand label_of(LabelId id) noexcept {
    return {.label = id, .kind = OperandKind::Label};
}

union PackedData {
#define OPERAND(Name, Wide, Packed, member) Packed member;
#include "def/operand_kind.def"
#undef OPERAND

    ConstId constant;
};
