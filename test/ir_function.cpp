#include "ir/function.hpp"

#include <cstdint>
#include <iostream>
#include <iterator>

namespace {
constexpr std::int64_t lo = INT32_MIN;
constexpr std::int64_t hi = INT32_MAX;
constexpr std::int64_t repeated = 4294967296LL;

bool matches(const IRFunction& fn, ConstId id, std::uint32_t expected, std::int64_t value) {
    if (id.index != expected || id.index >= fn.consts_.size()) return false;
    return fn.consts_[id.index] == static_cast<IntegerValue>(value);
}

bool check_add_constant() {
    IRFunction fn;
    constexpr std::int64_t values[] = {
        repeated, 8589934592LL, repeated, lo - 1, hi + 1, INT64_MIN, INT64_MAX
    };
    for (std::uint32_t i = 0; i < std::size(values); ++i) {
        const ConstId id = fn.add_constant(static_cast<IntegerValue>(values[i]));
        if (!matches(fn, id, i, values[i])) return false;
    }

    // 扩容后，旧编号仍须指向原值。相同的值按插入顺序分别编号。
    for (std::uint32_t i = 0; i < 4096; ++i) {
        if (fn.add_constant(static_cast<IntegerValue>(repeated + i)).index != std::size(values) + i) return false;
    }
    for (std::uint32_t i = 0; i < std::size(values); ++i) {
        if (!matches(fn, ConstId{i}, i, values[i])) return false;
    }
    return fn.consts_.size() == std::size(values) + 4096;
}

bool unpacked_immediate(const IRFunction& fn, const PackedOperand& packed, std::int64_t expected) {
    const Operand value = fn.unpack_operand(packed.kind, packed.data);
    return value.kind == OperandKind::Immediate && value.imm == static_cast<IntegerValue>(expected);
}

int check_immediates() {
    IRFunction fn;
    int failures = 0;
    constexpr std::int64_t small[] = {lo, hi, 0, -1};
    for (const auto value : small) {
        const auto result = fn.pack_operand(immediate(static_cast<IntegerValue>(value)));
        if (result.kind != OperandKind::Immediate || result.data.imm != value ||
            !unpacked_immediate(fn, result, value) || !fn.consts_.empty()) {
            std::cerr << "Expected inline immediate " << value << " with an empty pool\n";
            ++failures;
        }
    }

    // 输入都是未压缩的 Immediate，只有超出 int32_t 后才应得到 Constant。
    constexpr std::int64_t large[] = {lo - 1, hi + 1, repeated, repeated, INT64_MIN, INT64_MAX};
    for (std::uint32_t i = 0; i < std::size(large); ++i) {
        const auto value = large[i];
        const auto result = fn.pack_operand(immediate(static_cast<IntegerValue>(value)));
        if (result.kind == OperandKind::Constant && matches(fn, result.data.constant, i, value) &&
            unpacked_immediate(fn, result, value) && fn.consts_.size() == i + 1) {
            continue;
        }
        ++failures;
        std::cerr << "Expected pool[" << i << "] to round-trip " << value << ", got ";
        if (result.kind == OperandKind::Immediate) {
            std::cerr << "Immediate(" << result.data.imm << ')';
        } else if (result.kind == OperandKind::Constant) {
            const auto index = result.data.constant.index;
            std::cerr << "ConstId(" << index << ')';
            if (index < fn.consts_.size()) std::cerr << " -> " << fn.consts_[index];
        } else {
            std::cerr << "unexpected operand kind";
        }
        std::cerr << ", pool size " << fn.consts_.size() << '\n';
    }
    return failures;
}

int check_id_operands() {
    IRFunction fn;
    int failures = 0;
    // ID 的最高位也要保留，只有 UINT32_MAX 表示无效编号。
    constexpr std::uint32_t indices[] = {0, 37, 0x8000'0000U, UINT32_MAX - 1};
    for (const auto index : indices) {
        const auto result = fn.pack_operand({.result = InstId{index}, .kind = OperandKind::Result});
        const auto inst = fn.unpack_operand(result.kind, result.data);
        if (result.kind != OperandKind::Result || result.data.result != InstId{index} ||
            inst.kind != OperandKind::Result || inst.result != InstId{index}) {
            std::cerr << "Expected Result with InstId(" << index << ")\n";
            ++failures;
        }

        const auto slot = fn.pack_operand({.slot = SlotId{index}, .kind = OperandKind::Slot});
        const auto location = fn.unpack_operand(slot.kind, slot.data);
        if (slot.kind != OperandKind::Slot || slot.data.slot != SlotId{index} ||
            location.kind != OperandKind::Slot || location.slot != SlotId{index}) {
            std::cerr << "Expected Slot with SlotId(" << index << ")\n";
            ++failures;
        }

        const auto label = fn.pack_operand({.label = LabelId{index}, .kind = OperandKind::Label});
        const auto target = fn.unpack_operand(label.kind, label.data);
        if (label.kind != OperandKind::Label || label.data.label != LabelId{index} ||
            target.kind != OperandKind::Label || target.label != LabelId{index}) {
            std::cerr << "Expected Label with LabelId(" << index << ")\n";
            ++failures;
        }
    }
    if (!fn.consts_.empty()) {
        std::cerr << "Packing IDs added " << fn.consts_.size() << " constant pool entries\n";
        ++failures;
    }
    return failures;
}

int check_append() {
    IRFunction fn;
    // 对应 return 2 + 3 * 4; 后两条指令使用上一条实际返回的编号。
    const InstId mul = fn.append(IROpcode::Mul, immediate(3), immediate(4));
    const InstId add = fn.append(IROpcode::Add, immediate(2), result_of(mul));
    const InstId ret = fn.append(IROpcode::Ret, result_of(add));

    int failures = 0;
    if (mul != InstId{0} || add != InstId{1} || ret != InstId{2}) {
        std::cerr << "Expected Mul/Add/Ret IDs 0/1/2, got "
                  << mul.index << '/' << add.index << '/' << ret.index << '\n';
        ++failures;
    }
    if (fn.insts_.size() != 3 || !fn.consts_.empty()) {
        std::cerr << "Expected 3 instructions and an empty constant pool\n";
        return failures + 1;
    }

    const auto& product = fn.insts_[0];
    if (product.op != IROpcode::Mul || product.lhs_kind != OperandKind::Immediate ||
        product.rhs_kind != OperandKind::Immediate || product.lhs.imm != 3 || product.rhs.imm != 4) {
        std::cerr << "Expected instruction 0 to be Mul 3, 4\n";
        ++failures;
    }
    const auto& sum = fn.insts_[1];
    if (sum.op != IROpcode::Add || sum.lhs_kind != OperandKind::Immediate ||
        sum.rhs_kind != OperandKind::Result || sum.lhs.imm != 2 || sum.rhs.result != InstId{0}) {
        std::cerr << "Expected instruction 1 to be Add 2, %0\n";
        ++failures;
    }
    const auto& return_inst = fn.insts_[2];
    if (return_inst.op != IROpcode::Ret || return_inst.lhs_kind != OperandKind::Result ||
        return_inst.rhs_kind != OperandKind::Invalid || return_inst.lhs.result != InstId{1} ||
        fn.unpack_operand(return_inst.rhs_kind, return_inst.rhs).kind != OperandKind::Invalid) {
        std::cerr << "Expected instruction 2 to be Ret %1 with no rhs\n";
        ++failures;
    }
    return failures;
}

int check_append_constants() {
    IRFunction fn;
    // 一条指令写入两个常量。下一条指令的编号仍由指令表决定。
    const InstId sum = fn.append(IROpcode::Add,
                                 immediate(static_cast<IntegerValue>(INT64_MIN)),
                                 immediate(static_cast<IntegerValue>(INT64_MAX)));
    const InstId ret = fn.append(IROpcode::Ret, result_of(sum));
    if (sum != InstId{0} || ret != InstId{1} || fn.insts_.size() != 2 || fn.consts_.size() != 2) {
        std::cerr << "Expected Add/Ret IDs 0/1 and two constants\n";
        return 1;
    }

    const auto& add = fn.insts_[0];
    if (add.lhs_kind != OperandKind::Constant || add.rhs_kind != OperandKind::Constant ||
        !matches(fn, add.lhs.constant, 0, INT64_MIN) || !matches(fn, add.rhs.constant, 1, INT64_MAX) ||
        !unpacked_immediate(fn, {add.lhs_kind, add.lhs}, INT64_MIN) ||
        !unpacked_immediate(fn, {add.rhs_kind, add.rhs}, INT64_MAX)) {
        std::cerr << "Failed to restore both immediates from the stored Add\n";
        return 1;
    }
    return 0;
}

int check_append_arity() {
    int failures = 0;
    // 用需要入池的大整数，确认失败时还没开始压缩操作数。
    for (const auto op : {IROpcode::Mul, IROpcode::Add, IROpcode::Ret, IROpcode::RetNoValue}) {
        IRFunction fn;
        const Operand rhs = op == IROpcode::Ret ? immediate(4) : Operand{};
        const InstId id = fn.append(op, immediate(static_cast<IntegerValue>(repeated)), rhs);
        if (id.valid() || !fn.insts_.empty() || !fn.consts_.empty()) {
            std::cerr << "Expected " << ir_opcode_info(op)->spelling
                      << " to reject wrong operand count without modifying either table\n";
            ++failures;
        }
    }
    IRFunction fn;
    if (fn.append(IROpcode::Ret).valid() ||
        fn.append(IROpcode::Ret, {}, immediate(static_cast<IntegerValue>(repeated))).valid() ||
        fn.append(IROpcode::InValid).valid() ||
        fn.append(IROpcode::RetNoValue) != InstId{0} || !fn.consts_.empty() || fn.insts_.size() != 1 ||
        fn.insts_[0].lhs_kind != OperandKind::Invalid ||
        fn.insts_[0].rhs_kind != OperandKind::Invalid) {
        std::cerr << "Incorrect handling of missing operands or RetNoValue\n";
        ++failures;
    }
    return failures;
}

int check_invalid_operands() {
    IRFunction fn;
    if (fn.pack_operand({}).kind != OperandKind::Invalid ||
        fn.unpack_operand(OperandKind::Invalid, {}).kind != OperandKind::Invalid) {
        std::cerr << "Missing operand did not stay Invalid\n";
        return 1;
    }
#ifdef NDEBUG
    // Debug 下这些输入会触发断言。关闭断言后也不能越界读取或伪造常量。
    for (ConstId id : {ConstId{}, ConstId{0}}) {
        if (fn.unpack_operand(OperandKind::Constant, {.constant = id}).kind != OperandKind::Invalid) {
            std::cerr << "Empty pool accepted ConstId(" << id.index << ")\n";
            return 1;
        }
    }
    if (fn.pack_operand({.imm = 42, .kind = OperandKind::Constant}).kind != OperandKind::Invalid) {
        std::cerr << "Accepted Constant as an unpacked operand\n";
        return 1;
    }
#endif
    return 0;
}
} // namespace

int main() {
    int failures = 0;
    if (!check_add_constant()) {
        std::cerr << "Incorrect constant ID or pool value after append\n";
        ++failures;
    }
    failures += check_immediates();
    failures += check_id_operands();
    failures += check_append();
    failures += check_append_constants();
    failures += check_append_arity();
    failures += check_invalid_operands();
    std::cout << failures << " failures\n";
    return failures != 0;
}
