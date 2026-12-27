#pragma once

#include "instruction.hpp"

#include <cassert>
#include <cstdint>

#include <span>
#include <vector>
#include <string_view>
#include <utility>
#include <vector>

struct PackedOperand {
    OperandKind kind;
    PackedData data;
};

class IRFunction {
public:
    // 对有效输入，Invalid 表示分配不到常量编号。缺省操作数由 append 单独处理。
    [[nodiscard]] PackedOperand pack_operand(const Operand& operand) {
        if (operand.kind == OperandKind::Immediate &&
            !std::in_range<std::int32_t>(static_cast<std::int64_t>(operand.imm))
        ) {
            const ConstId id = add_constant(operand.imm);
            if (!id.valid()) {
                return {};
            }
            return {.kind = OperandKind::Constant, .data = {.constant = id}};
        }

        switch (operand.kind) {
#define OPERAND(Name, Wide, Packed, member)                         \
        case OperandKind::Name:                                    \
            return {.kind = operand.kind,                          \
                    .data = {.member = static_cast<Packed>(operand.member)}};
#include "def/operand_kind.def"
#undef OPERAND
        case OperandKind::Invalid:
            return {};
        case OperandKind::Constant:
            // Constant 只存在于压缩后的表示中，原始 Operand 没有 constant 成员。
            break;
        }
        assert(false && "pack_operand expects an unpacked operand");
        return {};
    }

    [[nodiscard]] Operand unpack_operand(OperandKind kind, const PackedData& data) const noexcept {
        switch (kind) {
        case OperandKind::Constant:
            if (data.constant.index >= consts_.size()) {
                assert(false && "ConstId out of range");
                return {};
            }
            // 常量池只是大整数的存储位置，读出来仍是完整的 64 位立即数。
            return {.imm = consts_[data.constant.index], .kind = OperandKind::Immediate};
        case OperandKind::Invalid:
            return {};
#define OPERAND(Name, Wide, Packed, member)                         \
        case OperandKind::Name:                                    \
            return {.member = static_cast<Wide>(data.member), .kind = kind};
#include "def/operand_kind.def"
#undef OPERAND
        }
        assert(false && "unknown packed operand kind");
        return {};
    }

    // 失败返回无效 InstId，指令表和常量池都保留追加前的内容。
    [[nodiscard]] InstId append(IROpcode op, Operand lhs = {}, Operand rhs = {},
                                IRIntType int_type = IRIntType::I64) {
        const IROpcodeInfo* info = ir_opcode_info(op);
        if (!info || insts_.size() >= InstId::invalid) {
            return {};
        }

        // 先检查位置再压缩。零元指令两侧都为空，一元指令只能使用左侧。
        const auto count = info->operand_count;
        const bool has_lhs = lhs.kind != OperandKind::Invalid;
        const bool has_rhs = rhs.kind != OperandKind::Invalid;
        if (count > 2 || has_lhs != (count >= 1) || has_rhs != (count == 2)) {
            return {};
        }

        const auto pool_size = consts_.size();
        PackedOperand l_res{};
        if (has_lhs) {
            l_res = pack_operand(lhs);
            if (l_res.kind == OperandKind::Invalid) {
                return {};
            }
        }

        // 二元指令的右侧压缩失败时，撤回左侧刚写入的常量。
        PackedOperand r_res{};
        if (has_rhs) {
            r_res = pack_operand(rhs);
            if (r_res.kind == OperandKind::Invalid) {
                consts_.resize(pool_size);
                return {};
            }
        }

        const InstId id{static_cast<std::uint32_t>(insts_.size())};
        insts_.push_back({
            .op = op,
            .lhs_kind = l_res.kind,
            .rhs_kind = r_res.kind,
            .int_type = int_type,
            .lhs = l_res.data,
            .rhs = r_res.data,
        });
        return id;
    }

    [[nodiscard]] std::span<const IRInst>
        instructions() const noexcept {
        return insts_;
    }

    std::string_view name() const noexcept {
        return func_name;
    }
    TypeId return_type() const noexcept {
        return return_type_;
    }
    std::span<const TypeId> param_types() const noexcept {
        return std::span<const TypeId>{slot_types_}
            .first(param_count_);
    }
    [[nodiscard]]
    SlotId add_local(TypeId type) {
        if (!type.valid() || slot_types_.size() >= SlotId::invalid) {
            return {};
        }

        const SlotId id{
            static_cast<std::uint32_t>(slot_types_.size())
        };

        slot_types_.push_back(type);
        return id;
    }

    [[nodiscard]]
    std::size_t slot_count() const noexcept {
        return slot_types_.size();
    }

    [[nodiscard]]
    TypeId slot_type(SlotId id) const noexcept {
        if (id.index >= slot_types_.size()) {
            return {};
        }
        return slot_types_[id.index];
    }

    [[nodiscard]] LabelId new_label() noexcept {
        if (label_count_ == LabelId::invalid) {
            return {};
        }

        return LabelId(label_count_++);
    }

    [[nodiscard]] std::uint32_t label_count() const noexcept {
        return label_count_;
    }

    size_t consts_size() const noexcept{
        return consts_.size();
    }
    void set_signature(
        std::string_view name,
        TypeId return_type,
        std::span<const TypeId> params
    ) {
        func_name = name;
        return_type_ = return_type;
        param_count_ = static_cast<std::uint32_t>(params.size());
        slot_types_.assign(params.begin(), params.end());
    }

private:
    [[nodiscard]] ConstId add_constant(IntegerValue value) {
        // UINT32_MAX 是无效编号。即使关闭断言，也必须在窄化和写入前检查。
        if (consts_.size() >= ConstId::invalid) {
            return {};
        }
        const ConstId id{static_cast<std::uint32_t>(consts_.size())};
        consts_.push_back(value);
        return id;
    }

    std::pmr::vector<IRInst> insts_;
    std::pmr::vector<IntegerValue> consts_;
    std::pmr::vector<TypeId> slot_types_;
    std::uint32_t param_count_{};
    std::uint32_t label_count_{};
    std::string func_name;
    TypeId return_type_;
};
