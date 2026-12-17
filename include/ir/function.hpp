#pragma once

#include "instruction.hpp"
#include "result.hpp"

#include <vector>

struct PackedOperand {
    OperandKind kind;
    PackedData data;
};

class IRFunction {
public:
    ConstId add_constant(std::int64_t value) {
        if (consts_.size() >= ConstId::invalid) {
            return {};
        }
        const ConstId id{static_cast<std::uint32_t>(consts_.size())};
        consts_.push_back(value);
        return id;
    }

    void append(IRInst inst) {
        insts_.push_back(inst);
    }

    CodeResult<PackedOperand> pack_operand(
        const Operand& operand
    ) {
        if (operand.kind == OperandKind::Immediate) {
            if (!std::in_range<std::int32_t>(operand.imm)) {
            const ConstId id = add_constant(operand.imm);

                return CodeResult<PackedOperand>::Ok({
                    .kind = OperandKind::Constant,
                    .data = {.constant = id},
                });
            }
        }
#define OPERAND(Name, Wide, Packed, member)                     \
    case OperandKind::Name:                                     \
        return CodeResult<PackedOperand>::Ok({                  \
            .kind = OperandKind::Name,                          \
            .data = {.member = static_cast<Packed>(operand.member)}, \
        });

        switch (operand.kind) {
            #include "def/operand_kind.def"
            case OperandKind::Invalid:
                return CodeResult<PackedOperand>::Ok({
                    .kind = OperandKind::Invalid,
                    .data = {}
                });
            case OperandKind::Constant:
                return CodeResult<PackedOperand>::Ok({
                    .kind = OperandKind::Constant,
                    .data = {.imm = static_cast<std::int32_t>(operand.imm)},
                });
        }
    }

private:
    std::pmr::vector<IRInst> insts_;
    std::pmr::vector<std::int64_t> consts_;
};
