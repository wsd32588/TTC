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
    return fn.consts_[id.index] == value;
}

bool check_add_constant() {
    IRFunction fn;
    constexpr std::int64_t values[] = {
        repeated, 8589934592LL, repeated, lo - 1, hi + 1, INT64_MIN, INT64_MAX
    };
    for (std::uint32_t i = 0; i < std::size(values); ++i) {
        const ConstId id = fn.add_constant(values[i]);
        if (!matches(fn, id, i, values[i])) return false;
    }

    // 扩容后，旧编号仍须指向原值。相同的值按插入顺序分别编号。
    for (std::uint32_t i = 0; i < 4096; ++i) {
        if (fn.add_constant(repeated + i).index != std::size(values) + i) return false;
    }
    for (std::uint32_t i = 0; i < std::size(values); ++i) {
        if (!matches(fn, ConstId{i}, i, values[i])) return false;
    }
    return fn.consts_.size() == std::size(values) + 4096;
}

int check_immediates() {
    IRFunction fn;
    int failures = 0;
    constexpr std::int64_t small[] = {lo, hi, 0, -1};
    for (const auto value : small) {
        const auto result = fn.pack_operand(Operand{.imm = value, .kind = OperandKind::Immediate});
        if (!result || result.value().kind != OperandKind::Immediate ||
            result.value().data.imm != value || !fn.consts_.empty()) {
            std::cerr << "Expected inline immediate " << value << " with an empty pool\n";
            ++failures;
        }
    }

    // 输入都是未压缩的 Immediate，只有超出 int32_t 后才应得到 Constant。
    constexpr std::int64_t large[] = {lo - 1, hi + 1, repeated, repeated, INT64_MIN, INT64_MAX};
    for (std::uint32_t i = 0; i < std::size(large); ++i) {
        const auto value = large[i];
        const auto result = fn.pack_operand(Operand{.imm = value, .kind = OperandKind::Immediate});
        if (result && result.value().kind == OperandKind::Constant &&
            matches(fn, result.value().data.constant, i, value) && fn.consts_.size() == i + 1) {
            continue;
        }
        ++failures;
        std::cerr << "Expected pool[" << i << "] = " << value << ", got ";
        if (!result) {
            std::cerr << result.error().message();
        } else if (result.value().kind == OperandKind::Immediate) {
            std::cerr << "Immediate(" << result.value().data.imm << ')';
        } else if (result.value().kind == OperandKind::Constant) {
            const auto index = result.value().data.constant.index;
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
        if (!result || result.value().kind != OperandKind::Result ||
            result.value().data.result != InstId{index}) {
            std::cerr << "Expected Result with InstId(" << index << ")\n";
            ++failures;
        }

        const auto slot = fn.pack_operand({.slot = SlotId{index}, .kind = OperandKind::Slot});
        if (!slot || slot.value().kind != OperandKind::Slot ||
            slot.value().data.slot != SlotId{index}) {
            std::cerr << "Expected Slot with SlotId(" << index << ")\n";
            ++failures;
        }

        const auto label = fn.pack_operand({.label = LabelId{index}, .kind = OperandKind::Label});
        if (!label || label.value().kind != OperandKind::Label ||
            label.value().data.label != LabelId{index}) {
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

// 若恢复接收 ConstId 的重载，空池必须拒绝无效编号和越界的 0。
template<class Function>
int check_empty_pool() {
    Function fn;
    if constexpr (requires(ConstId id) { fn.pack_operand(id); }) {
        int failures = 0;
        for (ConstId id : {ConstId{}, ConstId{0}}) {
            if (fn.pack_operand(id) || !fn.consts_.empty()) {
                std::cerr << "Empty pool accepted ConstId(" << id.index << ")\n";
                ++failures;
            }
        }
        return failures;
    } else {
        std::cout << "ConstId inputs rejected at compile time (no overload)\n";
        return 0;
    }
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
    failures += check_empty_pool<IRFunction>();
    std::cout << failures << " failures\n";
    return failures != 0;
}
