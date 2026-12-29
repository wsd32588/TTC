#include "ir/verify.hpp"
#include "ir/ir_builder.hpp"
#include "parser/parser.hpp"
#include "ast/builtin_type.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
using Op = IROpcode;
constexpr auto invalid = std::errc::invalid_argument;
constexpr auto out_of_range = std::errc::result_out_of_range;
constexpr auto unsupported = std::errc::operation_not_supported;
constexpr auto one = immediate(1);
constexpr auto large = immediate(4294967296LL);
constexpr auto first = result_of(InstId{0});
constexpr auto second = result_of(InstId{1});

int checks = 0;
int failures = 0;

void check(std::string_view name, const CodeResult<void>& result, std::errc expected = {}) {
    ++checks;
    if (expected == std::errc{}) {
        if (result) return;
        std::cerr << name << " expected Ok";
    } else {
        if (!result && result.error() == expected) return;
        std::cerr << name << " expected " << std::make_error_code(expected).message();
    }
    std::cerr << ", got " << (result ? "Ok" : result.error().message()) << '\n';
    ++failures;
}

// 构造用例时若 append 失败，不能把后续空函数的错误当成验证成功。
void append(IRFunction& fn, Op op, Operand lhs = {}, Operand rhs = {},
            IRIntType int_type = IRIntType::I64) {
    if (!fn.append(op, lhs, rhs, int_type).valid()) {
        std::cerr << "Failed to append test opcode " << static_cast<int>(op) << '\n';
        std::exit(EXIT_FAILURE);
    }
}

IRFunction returning(Operand value) {
    IRFunction fn;
    append(fn, Op::Ret, value);
    return fn;
}

void check_modules() {
    check("empty module", verify(IRModule{}));
    FileTable files;
    files.add("verify.c", R"(
        int left(void) { return 2 + 3 * 4; }
        int right(void) { return 8 - 3 - 2; }
        void notify(int x, int y) { return; }
        int main(void) {}

        int both(int x) { if (x) return 1; else return 2; return 9; }
        int yes(int x) { if (x) return 1; else x = 2; return x; }
        int no(int x) { if (x) x = 1; else return 2; return x; }
        int neither(int x) { if (x) x = 1; else x = 2; return x; }
        int single(int x) { if (x) return 1; return 2; }
        int chain(int x, int y) {
            if (x) return 1; else if (y) return 2; else return 3;
        }
        int nested(int x, int y) { if (x) if (y) return 1; return 2; }
    )");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("verify.c")) {
        std::cerr << "Could not open verify.c\n";
        std::exit(EXIT_FAILURE);
    }
    while (parser.current_token().kind != TokenKind::End) {
        const auto parsed = parser.function_definition();
        if (!parsed) {
            std::cerr << "verify.c: " << parsed.error().message() << '\n';
            std::exit(EXIT_FAILURE);
        }
    }
    const auto module = IRBuilder(unit).lower_module();
    if (!module || module.value().functions().size() != 11) {
        std::cerr << "Expected eleven functions from IRBuilder\n";
        std::exit(EXIT_FAILURE);
    }
    check("Parser -> IRBuilder -> verify", verify(module.value()));
    // 后七个函数的条件均取自参数。漏生成整个 if 时，直线 IR 也能通过 verify。
    for (const auto& fn : module.value().functions().subspan(4)) {
        unsigned branches = 0;
        unsigned jumps = 0;
        for (const auto& inst : fn.instructions()) {
            if (inst.op == Op::BrZero) ++branches;
            if (inst.op == Op::Jmp) ++jumps;
        }
        const auto name = fn.name();
        const unsigned expected_branches = name == "chain" || name == "nested" ? 2 : 1;
        const unsigned expected_jumps = name == "no" || name == "neither" ? 1 : 0;
        ++checks;
        if (branches != expected_branches || jumps != expected_jumps) {
            std::cerr << name << " expected BrZero/Jmp " << expected_branches << '/'
                      << expected_jumps << ", got " << branches << '/' << jumps << '\n';
            ++failures;
        }
    }

    // 第一个函数有合法的 %0。第二个函数不能沿用它，错误要传到模块。
    IRModule broken;
    IRFunction producer;
    append(producer, Op::Add, one, one);
    append(producer, Op::Ret, first);
    broken.add_function(std::move(producer));
    broken.add_function(returning(first));
    check("invalid result in second function", verify(broken), out_of_range);
}

void check_short_circuit_modules() {
    FileTable files;
    files.add("sc_verify.c", R"(
        int if_and(int a, int b) { if (a && b) return 1; return 0; }
        int if_or(int a, int b) { if (a || b) return 1; return 0; }
        int if_not_and(int a, int b) { if (!(a && b)) return 1; return 0; }
        int if_const(void) { if (!(0 && 1 / 0)) return 1; return 2; }
        int val_and(int a, int b) { return a && b; }
        int val_mix(int a, int b) { return (a && b) + (a || b); }
        int val_sc(int a) { return a && 1 / 0; }
        int assign_trunc(int b) { int a = 0; if (a = (b + 4294967296LL)) return 1; return 0; }
        int for_spin(void) { for (;;) {} }
        int for_return(void) { for (;;) return 7; }
        int for_continue_return(void) {
            for (int i = 0; 1; i = i + 1) { if (i < 3) continue; return i; }
        }
        int for_zero(void) { for (int i = 0; 0; 1 / 0) { 1 / 0; } return 8; }
    )");
    TranslationUnit unit;
    Parser parser(files, unit);
    if (!parser.open_main_file("sc_verify.c") || !parser.translation_unit()) {
        std::cerr << "Failed to parse sc_verify.c\n";
        std::exit(EXIT_FAILURE);
    }
    for (const auto mode : {std::optional<eval::EvalMode>{eval::EvalMode::Required},
                            std::optional<eval::EvalMode>{}}) {
        const auto module = IRBuilder(unit, mode).lower_module();
        if (!module || module.value().functions().size() != 12) {
            std::cerr << "Failed to lower sc_verify.c\n";
            std::exit(EXIT_FAILURE);
        }
        check(mode ? "short-circuit Required -> verify" : "short-circuit raw -> verify",
              verify(module.value()));
    }
}

void check_results() {
    check("ret 1", verify(returning(one)));
    check("ret %0 references itself", verify(returning(first)), out_of_range);
    check("ret %5", verify(returning(result_of(InstId{5}))), out_of_range);

    IRFunction self;
    append(self, Op::Mul, one, one);
    append(self, Op::Add, one, second);
    append(self, Op::Ret, second);
    check("add references itself on rhs", verify(self), out_of_range);

    IRFunction forward;
    append(forward, Op::Neg, second);
    append(forward, Op::Add, one, one);
    append(forward, Op::Ret, first);
    check("reference to a later instruction", verify(forward), out_of_range);

    // 用标签隔开两个返回，确保失败来自引用了不产生值的指令。
    IRFunction no_value;
    append(no_value, Op::Add, one, one);
    append(no_value, Op::Ret, first);
    append(no_value, Op::Label, label_of(no_value.new_label()));
    append(no_value, Op::Ret, second);
    check("using ret as a result", verify(no_value), invalid);
}

void check_termination() {
    check("empty function", verify(IRFunction{}), invalid);
    IRFunction no_return;
    append(no_return, Op::Add, one, one);
    check("missing return", verify(no_return), invalid);

    IRFunction bare;
    append(bare, Op::RetNoValue);
    check("ret_void", verify(bare));

    auto duplicate = returning(one);
    append(duplicate, Op::Ret, one);
    check("duplicate return", verify(duplicate), invalid);

    auto early = returning(one);
    append(early, Op::Add, one, one);
    append(early, Op::Ret, second);
    check("arithmetic after return", verify(early), invalid);
}

void check_unsupported() {
    check("ret L0", verify(returning({.label = LabelId{0}, .kind = OperandKind::Label})), unsupported);
    check("ret &0", verify(returning({.slot = SlotId{0}, .kind = OperandKind::Slot})), unsupported);
}

void check_branches() {
    // 两条指令可以引用同一前向标签。BrZero 的非零路径顺序执行。
    IRFunction forward;
    const auto target = label_of(forward.new_label());
    append(forward, Op::BrZero, one, target);
    append(forward, Op::Jmp, target);
    append(forward, Op::Label, target);
    append(forward, Op::Ret, one);
    check("shared forward target", verify(forward));

    IRFunction backward;
    const auto start = label_of(backward.new_label());
    append(backward, Op::Label, start);
    append(backward, Op::Jmp, start);
    check("backward jump at end", verify(backward));
    append(backward, Op::Ret, one);
    check("unlabeled instruction after jmp", verify(backward), invalid);

    IRFunction duplicate;
    const auto repeated = label_of(duplicate.new_label());
    append(duplicate, Op::Label, repeated);
    append(duplicate, Op::Label, repeated);
    append(duplicate, Op::Ret, one);
    check("duplicate label", verify(duplicate), invalid);

    IRFunction unused;
    (void)unused.new_label();
    append(unused, Op::Ret, one);
    check("unused label needs no definition", verify(unused));

    IRFunction last;
    const auto top = label_of(last.new_label());
    append(last, Op::Label, top);
    append(last, Op::BrZero, one, top);
    check("BrZero without fallthrough", verify(last), invalid);

    for (const auto op : {Op::Label, Op::Jmp, Op::BrZero}) {
        // 为 BrZero 保留合法的非零路径，避免终结指令检查掩盖目标错误。
        const auto with_target = [op](Operand dest) {
            IRFunction fn;
            if (op == Op::BrZero) append(fn, op, one, dest);
            else append(fn, op, dest);
            if (op != Op::Jmp) append(fn, Op::Ret, one);
            return fn;
        };
        const std::string name{ir_opcode_info(op)->spelling};
        check(name + " immediate target", verify(with_target(one)), invalid);
        auto fn = with_target(label_of(LabelId{0}));
        check(name + " target out of range", verify(fn), out_of_range);
        if (op != Op::Label) {
            (void)fn.new_label();
            check(name + " target allocated but undefined", verify(fn), invalid);
        }
    }

    IRFunction condition;
    const auto end = label_of(condition.new_label());
    append(condition, Op::BrZero, first, end);
    append(condition, Op::Label, end);
    append(condition, Op::Ret, one);
    check("BrZero references itself", verify(condition), out_of_range);
    condition.insts_[0].lhs_kind = OperandKind::Invalid;
    check("BrZero missing condition", verify(condition), invalid);

    forward.insts_[2].rhs_kind = OperandKind::Immediate;
    forward.insts_[2].rhs.imm = 123;
    check("label with extra operand", verify(forward), invalid);
}

// 以下用例先构造合法 IR，再直接改动压缩后的指令，模拟变换过程写坏数据。
void check_constants() {
    auto fn = returning(large);
    check("ret constant 0", verify(fn));
    fn.insts_[0].lhs.constant = ConstId{1};
    check("constant index equals pool size", verify(fn), out_of_range);

    IRFunction rhs;
    append(rhs, Op::Add, one, large);
    append(rhs, Op::Ret, first);
    check("valid rhs constant", verify(rhs));
    rhs.insts_[0].rhs.constant = ConstId{};
    check("invalid rhs constant", verify(rhs), out_of_range);
}

void check_instruction_shape() {
    IRFunction binary;
    append(binary, Op::Add, one, one);
    append(binary, Op::Ret, one);
    auto& add = binary.insts_[0];
    add.op = Op::InValid;
    check("invalid opcode", verify(binary), invalid);
    add.op = static_cast<Op>(127);
    check("unknown opcode", verify(binary), invalid);
    add.op = Op::Add;
    add.rhs_kind = OperandKind::Invalid;
    check("add missing rhs", verify(binary), invalid);
    add.rhs_kind = OperandKind::Immediate;
    add.lhs_kind = OperandKind::Invalid;
    check("add missing lhs", verify(binary), invalid);

    auto unary = returning(one);
    auto& ret = unary.insts_[0];
    ret.lhs_kind = static_cast<OperandKind>(127);
    check("unknown operand kind", verify(unary), invalid);
    ret.lhs_kind = OperandKind::Invalid;
    check("ret missing lhs", verify(unary), invalid);
    ret.rhs_kind = OperandKind::Immediate;
    ret.rhs.imm = 2;
    check("ret with only rhs", verify(unary), invalid);
    ret.lhs_kind = OperandKind::Immediate;
    check("ret with extra rhs", verify(unary), invalid);
    ret.op = Op::RetNoValue;
    ret.rhs_kind = OperandKind::Invalid;
    check("ret_void with lhs", verify(unary), invalid);
}

IRFunction load_function(
    std::span<const TypeId> params,
    SlotId slot,
    IRIntType int_type
) {
    IRFunction fn;
    fn.set_signature("load", ast::int_type, params);
    append(fn, Op::LoadSlot, slot_of(slot), {}, int_type);
    append(fn, Op::Ret, first);
    return fn;
}

void check_load_slot() {
    const TypeId params[] = {
        ast::int_type,
        ast::unsigned_int_type,
        ast::long_long_type,
        ast::unsigned_long_long_type,
    };
    const IRIntType matching[] = {
        IRIntType::I32,
        IRIntType::U32,
        IRIntType::I64,
        IRIntType::U64,
    };
    constexpr std::string_view matching_names[] = {
        "LoadSlot int -> I32",
        "LoadSlot unsigned int -> U32",
        "LoadSlot long long -> I64",
        "LoadSlot unsigned long long -> U64",
    };
    for (std::size_t i = 0; i < std::size(params); ++i) {
        const auto fn = load_function(
            params, SlotId{static_cast<std::uint32_t>(i)}, matching[i]);
        check(matching_names[i], verify(fn));
    }

    const struct {
        std::size_t slot;
        IRIntType int_type;
        std::string_view name;
    } mismatches[] = {
        {0, IRIntType::I64, "LoadSlot int width mismatch"},
        {0, IRIntType::U32, "LoadSlot int signedness mismatch"},
        {0, IRIntType::U64, "LoadSlot int width and signedness mismatch"},
        {1, IRIntType::I32, "LoadSlot unsigned int signedness mismatch"},
        {2, IRIntType::U64, "LoadSlot long long signedness mismatch"},
        {3, IRIntType::I64, "LoadSlot unsigned long long signedness mismatch"},
    };
    for (const auto& mismatch : mismatches) {
        const auto fn = load_function(
            params,
            SlotId{static_cast<std::uint32_t>(mismatch.slot)},
            mismatch.int_type);
        check(mismatch.name, verify(fn), invalid);
    }

    const SlotId out_of_range_slots[] = {
        SlotId{4},
        SlotId{5},
        SlotId{},
    };
    constexpr std::string_view out_of_range_names[] = {
        "LoadSlot slot equals parameter count",
        "LoadSlot slot beyond parameter count",
        "LoadSlot invalid slot id",
    };
    for (std::size_t i = 0; i < std::size(out_of_range_slots); ++i) {
        const auto fn = load_function(
            params, out_of_range_slots[i], IRIntType::I32);
        check(out_of_range_names[i], verify(fn), out_of_range);
    }

    IRFunction empty_signature;
    append(empty_signature, Op::LoadSlot, slot_of(SlotId{0}), {}, IRIntType::I32);
    append(empty_signature, Op::Ret, first);
    check("LoadSlot with empty parameter list",
          verify(empty_signature), out_of_range);

    const struct {
        Operand operand;
        std::string_view name;
    } wrong_operands[] = {
        {one, "LoadSlot immediate operand"},
        {first, "LoadSlot result operand"},
        {{.label = LabelId{0}, .kind = OperandKind::Label},
         "LoadSlot label operand"},
    };
    for (const auto& wrong : wrong_operands) {
        IRFunction fn;
        fn.set_signature("load", ast::int_type, params);
        append(fn, Op::LoadSlot, wrong.operand);
        append(fn, Op::Ret, first);
        check(wrong.name, verify(fn), invalid);
    }

    auto invalid_kind = load_function(params, SlotId{0}, IRIntType::I32);
    invalid_kind.insts_[0].lhs_kind = OperandKind::Invalid;
    check("LoadSlot invalid operand kind", verify(invalid_kind), invalid);

    auto constant_kind = load_function(params, SlotId{0}, IRIntType::I32);
    constant_kind.insts_[0].lhs_kind = OperandKind::Constant;
    check("LoadSlot constant operand kind", verify(constant_kind), invalid);

    auto extra_rhs = load_function(params, SlotId{0}, IRIntType::I32);
    extra_rhs.insts_[0].rhs_kind = OperandKind::Immediate;
    extra_rhs.insts_[0].rhs.imm = 1;
    check("LoadSlot with rhs operand", verify(extra_rhs), invalid);
}
} // namespace

int main() {
    check_modules();
    check_short_circuit_modules();
    check_results();
    check_termination();
    check_unsupported();
    check_branches();
    check_constants();
    check_instruction_shape();
    check_load_slot();
    std::cout << checks << " verifier checks, " << failures << " failures\n";
    return failures != 0;
}
