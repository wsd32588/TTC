#include "ast/id.hpp"

#include <cstdint>
#include <iostream>

// 在引入 IRFunction 前只为这个测试特化 ConstId。编号 0、1 可用，2 表示耗尽。
// 这样能执行真实的追加和回滚路径，无需分配数十 GiB 的常量池。
struct ConstTag;
template<>
struct ast::Id<ConstTag> {
    static constexpr std::uint32_t invalid = 2;
    std::uint32_t index = invalid;

    constexpr bool valid() const noexcept { return index != invalid; }
};

#include "ir/function.hpp"

int main() {
    IRFunction fn;
    const Operand small{.imm = 7, .kind = OperandKind::Immediate};
    const Operand lo{.imm = static_cast<IntegerValue>(INT64_MIN), .kind = OperandKind::Immediate};
    const Operand hi{.imm = INT64_MAX, .kind = OperandKind::Immediate};

    const auto first = fn.pack_operand(lo);
    if (first.kind != OperandKind::Constant || first.data.constant.index != 0) {
        std::cerr << "Expected the first constant at index 0\n";
        return 1;
    }

    // 只剩一个编号。左侧先用掉它，右侧失败后应能重新使用它。
    if (fn.append(IROpcode::Add, hi, lo).valid() ||
        fn.append(IROpcode::Add, small, hi) != InstId{0}) {
        std::cerr << "Failed append consumed a constant or instruction ID\n";
        return 1;
    }
    const Operand restored = fn.unpack_operand(first.kind, first.data);
    if (restored.kind != OperandKind::Immediate || restored.imm != lo.imm) {
        std::cerr << "Rollback corrupted an earlier constant\n";
        return 1;
    }

    // 池满时，直接压缩、左侧入池、右侧入池都必须报告失败。
    if (fn.pack_operand(hi).kind != OperandKind::Invalid ||
        fn.append(IROpcode::Neg, hi).valid() ||
        fn.append(IROpcode::Add, small, lo).valid() ||
        fn.append(IROpcode::Ret, small) != InstId{1}) {
        std::cerr << "Only the inline Ret should succeed with a full pool\n";
        return 1;
    }
    return 0;
}
