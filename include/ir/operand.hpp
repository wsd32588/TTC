#pragma once

#include <cstdint>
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

union PackedData {
#define OPERAND(Name, Wide, Packed, member) Packed member;
#include "def/operand_kind.def"
#undef OPERAND

    ConstId constant;
};
