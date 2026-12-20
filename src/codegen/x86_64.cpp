#include "codegen/x86_64.hpp"

#include "ast/order.hpp"
#include "eval/evaluator.hpp"
#include "codegen/stack_frame.hpp"
#include "platform/platform.hpp"

#include <ostream>
#include <system_error>

namespace codegen {
void dump(std::ostream& os) {
    os << "line 1\n" << "line 2\n";
}

void x86_64::emit_address(Reg base, std::int32_t disp) {
    out_ << '[' << reg_str(base);
    if (disp > 0) out_ << '+';
    if (disp != 0) out_ << disp;
    out_ << ']';
}

void x86_64::emit(const MInst& inst) {
    out_ << "    " << opcode_spelling(inst.op);

    switch (inst.mode) {
    case OperandMode::None:
        break;

    case OperandMode::Reg:
        out_ << ' ' << reg_str(inst.dst);
        break;

    case OperandMode::RegReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << reg_str(inst.src);
        break;

    case OperandMode::ImmReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << inst.imm;
        break;
    case OperandMode::RegMem:
        out_ << ' ' << reg_str(inst.dst)
            << ", " << reg_ptr_prefix(inst.dst);
        emit_address(inst.src, inst.reserved);
        break;

    case OperandMode::MemReg:
        out_ << ' ' << reg_ptr_prefix(inst.src);
        emit_address(inst.dst, inst.reserved);
        out_ << ", " << reg_str(inst.src);
        break;
    }
    out_ << '\n';
}

CodeResult<void> x86_64::generate() {
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const FunctionDecl& fn : unit_.functions.top_level()) {
        TRY_VOID(emit_function(fn));
    }
    out_ << ".section .note.GNU-stack,\"\",@progbits\n";
    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::generate(const IRModule& module) {
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const auto& func : module.functions()) {
        TRY_VOID(emit_function(func));
    }
    out_ << ".section .note.GNU-stack,\"\",@progbits\n";
    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::emit_function(const FunctionDecl& fn) {
    out_ << ".globl " << fn.name << '\n';
    out_ << fn.name << ":\n";

    const bool terminated = TRY(emit_stmt(fn.body));
    if (!terminated) {
        if (fn.name == "main") {
            emit(MInst::Mov(Reg::Eax, 0));
        }
        emit(MInst::Ret());
    }

    return CodeResult<void>::Ok();
}

CodeResult<void> x86_64::emit_function(const IRFunction& fn) {
    const auto insts = fn.instructions();
    /*std::size_t result_count = 0;

    for (std::size_t i = 0; i < insts.size(); ++i) {
        const auto* info = ir_opcode_info(insts[i].op);

        if (info->has_result) {
            result_count = i + 1;
        }
    }*/
    const auto frame = TRY(layout_frame(
        insts.size() - 1,
        kDefaultPlatform.stack_alignment 
    ));

    out_ << ".globl " << fn.name() << '\n';
    out_ << fn.name() << ":\n";
     
    emit_prologue(frame.frame_size);

    for (std::uint32_t i = 0; i < insts.size(); ++i) {
        TRY_VOID(emit_inst(fn, InstId{i}, frame));
    }

    return CodeResult<void>::Ok();
}

// 每棵子树结束时，结果在 rax 中，rsp 恢复到进入这棵子树时的位置。
CodeResult<void> x86_64::emit_expr(ExprId id) {
    const auto& table = unit_.expressions;
    const Expr* root = table.get(id);
    if (!root) return make_error_code(EvalError::NullNode);
    // 整数字面量在两种模式下都只需要一条 mov。
    if (root->kind == ExprKind::Integer) {
        emit(MInst::Mov(Reg::Rax, root->integer_value));
        return CodeResult<void>::Ok();
    }

    // 当前 AST 的叶子全是整数。关闭折叠时只遍历一次，直接生成运算指令。
    if (eval_ctx_) {
        const auto value = TRY(eval::stack_eval(table, id, *eval_ctx_));
        emit(MInst::Mov(Reg::Rax, value));
        return CodeResult<void>::Ok();
    }

    auto visitor = [this](const Expr& node, VisitEvent event) -> CodeResult<void> {
        switch (event) {
        case VisitEvent::Enter:
            if (node.kind == ExprKind::Integer) emit(MInst::Mov(Reg::Rax, node.integer_value));
            break;
        case VisitEvent::Between:
            // 右子树会覆盖 rax，先保存左子树的结果。
            if (node.kind == ExprKind::Binary) emit(MInst::Push(Reg::Rax));
            break;
        case VisitEvent::Leave:
            if (node.kind == ExprKind::Unary) return emit_unary(node.op);
            if (node.kind == ExprKind::Binary) {
                emit(MInst::Mov(Reg::Rcx, Reg::Rax)); // rhs
                emit(MInst::Pop(Reg::Rax));           // lhs
                return emit_binary(node.op);
            }
            break;
        }
        return CodeResult<void>::Ok();
    };
    return traverse_ast<TraversalOrder::Events>(table, id, visitor);
}

CodeResult<void> x86_64::emit_unary(TokenKind op) {
    switch (op) {
    case TokenKind::Plus:  break;
    case TokenKind::Minus: emit(MInst::Neg(Reg::Rax)); break;
    case TokenKind::Tilde: emit(MInst::Not(Reg::Rax)); break;
    case TokenKind::Bang:
        emit(MInst::Test(Reg::Rax, Reg::Rax));
        emit(MInst::Sete(Reg::Al));
        emit(MInst::Movzx(Reg::Eax, Reg::Al));
        break;
    default: return make_error_code(EvalError::InvalidOperator);
    }
    return CodeResult<void>::Ok();
}

// rax = lhs，rcx = rhs，保持减法、除法和取模的操作数顺序。
CodeResult<void> x86_64::emit_binary(TokenKind op) {
    switch (op) {
    case TokenKind::Plus:  emit(MInst::Add(Reg::Rax, Reg::Rcx)); break;
    case TokenKind::Minus: emit(MInst::Sub(Reg::Rax, Reg::Rcx)); break;
    case TokenKind::Star:  emit(MInst::Imul(Reg::Rax, Reg::Rcx)); break;
    case TokenKind::Slash:
    case TokenKind::Modulo:
        emit(MInst::Cqo());          // 将有符号被除数扩展到 rdx:rax。
        emit(MInst::Idiv(Reg::Rcx)); // 商在 rax，余数在 rdx。
        if (op == TokenKind::Modulo) emit(MInst::Mov(Reg::Rax, Reg::Rdx));
        break;
    default: return make_error_code(EvalError::InvalidOperator);
    }
    return CodeResult<void>::Ok();
}

CodeResult<bool> x86_64::emit_stmt(StmtId id) {
    const Stmt* value = unit_.statements.get(id);

    if (!value) {
        return make_error_code(std::errc::invalid_argument);
    }

    switch (value->kind) {
        case StmtKind::Compound: {
            for (const auto& child : unit_.statements.children(id)) {
                if (TRY(emit_stmt(child))) {
                    return CodeResult<bool>::Ok(true);
                }
            }
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Return: {
            if (value->expr.valid()) {
                TRY_VOID(emit_expr(value->expr));
            }
            emit(MInst::Ret());
            break;
        }
        case StmtKind::Expression: {
            if (value->expr.valid()) {
                TRY_VOID(emit_expr(value->expr));
            }
            return CodeResult<bool>::Ok(false);
        }
    }
    return CodeResult<bool>::Ok(true);
}

CodeResult<void> x86_64::load_operand(
    const Operand& operand,
    Reg dst,
    const StackFrame& frame
) {
    switch (operand.kind) {
        case OperandKind::Immediate:
            emit(MInst::Mov(dst, operand.imm));
            return CodeResult<void>::Ok();

        case OperandKind::Result:
            emit(MInst::Mov(
                dst,
                Reg::Rbp,
                static_cast<std::int32_t>(
                    frame.result_offset(operand.result)
                )
            ));
            return CodeResult<void>::Ok();
        default:
            return std::make_error_code(
                std::errc::invalid_argument
            );
    }
}

void x86_64::store_result(
    InstId id,
    Reg src,
    const StackFrame& frame
) {
    emit(MInst::Mov(Reg::Rbp,
        static_cast<std::int32_t>(frame.result_offset(id)),src)
    );
}

CodeResult<void> x86_64::emit_inst(
    const IRFunction& fn,
    InstId id,
    const StackFrame& frame
) {
    const IRInst& inst = fn.instructions()[id.index];

    switch (inst.op) {
        case IROpcode::Add:
        case IROpcode::Sub:
        case IROpcode::Mul:
        case IROpcode::Div:
        case IROpcode::Rem: {
            const Operand lhs = fn.unpack_operand(
                inst.lhs_kind, inst.lhs
            );
            const Operand rhs = fn.unpack_operand(
                inst.rhs_kind, inst.rhs
            );
            TRY_VOID(load_operand(lhs, Reg::Rax, frame));
            TRY_VOID(load_operand(rhs, Reg::Rcx, frame));
            switch (inst.op) {
            case IROpcode::Sub: {
                    emit(MInst::Sub(Reg::Rax, Reg::Rcx));
                    break;
                }
                case IROpcode::Add: {
                    emit(MInst::Add(Reg::Rax, Reg::Rcx));
                    break;
                }
                case IROpcode::Mul: {
                    emit(MInst::Imul(Reg::Rax, Reg::Rcx));
                    break;
                }
                case IROpcode::Div:
                case IROpcode::Rem: {
                    emit(MInst::Cqo());
                    emit(MInst::Idiv(Reg::Rcx));
                    if (inst.op == IROpcode::Rem) {
                        emit(MInst::Mov(Reg::Rax, Reg::Rdx));
                    }
                    break;
                }
            }
            store_result(id, Reg::Rax, frame);
            return CodeResult<void>::Ok();
        }
        case IROpcode::Ret: {
            const Operand lhs = fn.unpack_operand(
                inst.lhs_kind, inst.lhs
            );
            TRY_VOID(load_operand(lhs, Reg::Rax, frame));
            emit_epilogue();
            return CodeResult<void>::Ok();
        }
        case IROpcode::RetNoValue: {
            emit_epilogue();
            return CodeResult<void>::Ok();
        }
        case IROpcode::Neg:
        case IROpcode::BitNot:
        case IROpcode::LogicNot: {
            const Operand lhs = fn.unpack_operand(
                inst.lhs_kind, inst.lhs
            );
            TRY_VOID(load_operand(lhs, Reg::Rax, frame));
            switch (inst.op) {
                case IROpcode::Neg: {
                    emit(MInst::Neg(Reg::Rax));
                    break;
                }
                case IROpcode::BitNot: {
                    emit(MInst::Not(Reg::Rax));
                    break;
                }
                case IROpcode::LogicNot: {
                    // 假设操作数在 Rax / Eax，结果需要返回 32 位 int (0 或 1)
                    emit(MInst::Test(Reg::Rax, Reg::Rax)); // 检查 RAX 是否为 0，设置 ZF 标志位
                    emit(MInst::Sete(Reg::Al));            // 如果等于 0 (ZF=1)，将 AL 置为 1，否则置为 0
                    emit(MInst::Movzx(Reg::Eax, Reg::Al)); // 将 AL 零扩展到 EAX（顺便自动清零整个 64 位 RAX 的高位
                }
            }
            store_result(id, Reg::Rax, frame);
                return CodeResult<void>::Ok();
        }
      
        default:
            return std::make_error_code(
                std::errc::invalid_argument
            );
    }
}

void x86_64::emit_prologue(std::size_t frame_size) {
    assert(frame_size <= std::numeric_limits<std::int32_t>::max());
    emit(MInst::Push(Reg::Rbp));
    emit(MInst::Mov(Reg::Rbp, Reg::Rsp));
    if (frame_size != 0) {
        emit(MInst::Sub(Reg::Rsp, static_cast<std::int32_t>(frame_size)));
    }
}

void x86_64::emit_epilogue() {
    emit(MInst::Leave());
    emit(MInst::Ret());
}
} // namespace codegen