/**
 * @file dump.cpp
 * @brief IRFunction/IRModule 的文本 IR 格式实现。
 *
 * @par 数据所有权
 * 不拥有 IR 或输出流；按 const 引用读取函数/模块，把字符写入调用方流。
 * 不缓存对象、不关闭或刷新流；输出流必须在调用期间有效。
 *
 * @par 与其他模块的关系
 * 使用 IRFunction::instructions()/unpack_operand()、IROpcodeInfo 的
 * spelling/operand_count/has_result 和 ast::type_spelling。CLI 的 --dump-ir
 * 使用本接口，多个测试逐字比较输出；格式变化需要同步测试预期。dump 不调用
 * verify。
 *
 * @par 设计约束
 * - 单函数格式：有结果的指令写 "%<下标> = "，零/一/二元操作数依次写
 *   "spelling"、"spelling lhs"、"spelling lhs, rhs"；操作数文本为有符号
 *   十进制立即数、L<标签>、&<槽>、%<结果>；每条指令以 '\n' 结束。
 * - 模块格式：函数头 "<返回类型> <链接名>(<参数类型,...>) {"，空参数表写作
 *   "(void)"，函数体逐条输出，最后 "}"；函数之间恰好一个空行，末尾无空行。
 * - 输出是调试表示，不是可重新解析的输入；不显示函数名（单函数重载）、
 *   参数名、源码位置或链接属性，也不做 IR 合法性检查。
 */
#include "ir/dump.hpp"
#include "ast/builtin_type.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"

#include <ostream>

namespace {
/// 打印单个操作数文本；Constant 通过 unpack_operand 还原为 Immediate。
/// 无效种类不输出字符；kind 与 data 的匹配由调用方/IR 构造路径保证。
void dump_operand(
    const IRFunction& fn,
    const Operand& op,
    std::ostream& out
) {
    switch (op.kind) {
        case OperandKind::Immediate:
            out << static_cast<std::int64_t>(op.imm);
            return;
        case OperandKind::Label:
            out << 'L' << op.label.index;
            return;
        case OperandKind::Slot:
            out << '&' << op.slot.index;
            return;
        case OperandKind::Result:
            out << '%' << op.result.index;
            return;
        case OperandKind::Invalid:
            return;
        case OperandKind::Constant:
            assert(false && "Constant should have been unpacked");
            return;
        case OperandKind::CallSite: {
            const CallSite* call_site = fn.call_site(op.call_site);
            const std::span<const Operand> args = fn.arguments(op.call_site);
            if (!call_site) {
                return;
            }
            out << call_site->callee << "(";
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (i != 0) out << ", ";
                dump_operand(fn, args[i], out);
            }
            out << ")";
            return;
        }
    }
}

void dump_operand(
    const IRFunction& fn, const OperandKind kind,
    const PackedData data, std::ostream& out
) {
    const auto op = fn.unpack_operand(kind, data);
    dump_operand(fn, op, out);
}
} // namespace

/**
 * @brief 逐条打印函数的指令流，不打印函数头。
 * @param fn 要打印的函数；按 instructions() 顺序输出。
 * @param out 接收文本的流。
 * @post 每条指令一行（含换行）；空函数不产生输出。
 * @warning 不验证 IR；Debug 下无效操作码触发断言，关闭断言后打印
 *          "<invalid>\n"；常量池下标越界会在 unpack_operand 中断言或使其
 *          返回 Invalid，操作数文本可能缺失。
 * @par Complexity
 * O(指令数) 次遍历和输出。
 * @see dump_ir(const IRModule&, std::ostream&), verify
 */
void dump_ir(
    const IRFunction& fn,
    std::ostream& out
) {
    const std::span<const IRInst> insts = fn.instructions();

    for (std::size_t i = 0; i < insts.size(); ++i) {
        const IRInst& inst = insts[i];
        const IROpcodeInfo* info = ir_opcode_info(inst.op);
        assert(info != nullptr && "dump_ir expects valid opcodes");
        if (!info) {
            // 关闭断言时仍逐行输出，避免把一个无法识别的指令静默吞掉。
            out << "<invalid>\n";
            continue;
        }

        // 结果的编号由指令在表中的位置决定；不产生结果的指令没有定义前缀。
        if (info->has_result) {
            out << '%' << i << " = ";
        }

        out << info->spelling;

        if (info->operand_count >= 1) {
            out << ' ';
            dump_operand(fn, inst.lhs_kind, inst.lhs, out);
        }

        if (info->operand_count >= 2) {
            out << ", ";
            dump_operand(fn, inst.rhs_kind, inst.rhs, out);
        }

        out << '\n';
    }
}

/**
 * @brief 按顺序打印模块中的所有函数，函数之间空一行。
 * @param module 要打印的模块；函数按 functions() 顺序输出。
 * @param out 接收文本的流。
 * @post 空模块无输出；非空模块以最后一个函数的 "}" 和换行结束，不追加空行。
 * @warning 只使用 ast::type_spelling 和 fn.name()/param_types()；无效 TypeId
 *          显示 "<invalid-type>"，函数名必须已由 IRFunction 拥有。
 * @par Complexity
 * O(函数数 + 总指令数)。
 * @see dump_ir(const IRFunction&, std::ostream&)
 */
void dump_ir(
    const IRModule& module, std::ostream& out
) {
    const auto functions = module.functions();
    for (std::size_t i = 0; i < functions.size(); ++i) {
        // 函数之间用一个空行分隔；不输出尾随空行，测试按此逐字比较。
        if (i != 0) out << '\n';
        const IRFunction& fn = functions[i];
        out << ast::type_spelling(fn.return_type()) << ' ' << fn.name() << '(';

        // Parser 把 () 和 (void) 都保存为空形参表，转储统一写作 (void)。
        const auto params = fn.param_types();
        if (params.empty()) out << ast::type_spelling(ast::void_type);
        for (std::size_t j = 0; j < params.size(); ++j) {
            if (j != 0) out << ", ";
            out << ast::type_spelling(params[j]);
        }
        out << ") {\n";
        dump_ir(fn, out);
        out << "}\n";
    }
}
