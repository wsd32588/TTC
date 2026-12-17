#include "ir/dump.hpp"
#include "ir/function.hpp"

#include <cstdint>
#include <iostream>
#include <sstream>
#include <string_view>

namespace {
Operand immediate(std::int64_t value) {
    return {.imm = value, .kind = OperandKind::Immediate};
}

Operand result_of(InstId id) {
    return {.result = id, .kind = OperandKind::Result};
}

bool check_dump(std::string_view expression, const IRFunction& fn, std::string_view expected) {
    std::ostringstream out;
    dump_ir(fn, out);
    if (out.view() == expected) return true;

    std::cerr << expression << "\nExpected:\n" << expected << "Actual:\n" << out.view() << '\n';
    return false;
}
} // namespace

int main() {
    // 手工构造未折叠的 IR，逐字核对操作数、指令编号和每行末尾的换行。
    IRFunction arithmetic;
    const auto mul = arithmetic.append(IROpcode::Mul, immediate(3), immediate(4));
    const auto sum = arithmetic.append(IROpcode::Add, immediate(2), result_of(mul));
    const auto ret_sum = arithmetic.append(IROpcode::Ret, result_of(sum));

    IRFunction negation;
    const auto add = negation.append(IROpcode::Add, immediate(2), immediate(3));
    const auto neg = negation.append(IROpcode::Neg, result_of(add));
    const auto ret_neg = negation.append(IROpcode::Ret, result_of(neg));

    if (!mul.valid() || !sum.valid() || !ret_sum.valid() ||
        !add.valid() || !neg.valid() || !ret_neg.valid()) {
        std::cerr << "Failed to build IR for dump tests\n";
        return 1;
    }

    const bool binary_ok = check_dump("2 + 3 * 4", arithmetic,
        "%0 = mul 3, 4\n"
        "%1 = add 2, %0\n"
        "ret %1\n");
    const bool unary_ok = check_dump("-(2 + 3)", negation,
        "%0 = add 2, 3\n"
        "%1 = neg %0\n"
        "ret %1\n");
    return binary_ok && unary_ok ? 0 : 1;
}
