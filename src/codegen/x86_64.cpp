#include "codegen/x86_64.hpp"

#include "ast/order.hpp"
#include "eval/evaluator.hpp"

#include <ostream>
#include <system_error>

namespace codegen {
void dump(std::ostream& os) {
    os << "line 1\n" << "line 2\n";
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
    }

    out_ << '\n';
}

void x86_64::emit_mov(Reg dst, std::int64_t imm) {
    emit(MInst::imm_reg(Opcode::Mov, imm, dst));
}
void x86_64::emit_mov(Reg dst, Reg src) {
    emit(MInst::reg_reg(Opcode::Mov, dst, src));
}

void x86_64::emit_binop(Opcode op, Reg dst, Reg src) {
    emit(MInst::reg_reg(op, dst, src));
}

void x86_64::emit_push(Reg r) {
    emit(MInst::unary(Opcode::Push, r));
}
void x86_64::emit_pop(Reg r) {
    emit(MInst::unary(Opcode::Pop, r));
}
void x86_64::emit_ret() {
    emit(MInst::nullary(Opcode::Ret));
}

void x86_64::emit_idiv(Reg r) {
    emit(MInst::unary(Opcode::Idiv, r));
}

void x86_64::emit_cqo() {
    emit(MInst::nullary(Opcode::Cqo));
}

void x86_64::emit_neg(Reg r) {
    emit(MInst::unary(Opcode::Neg, r));
}

CodeResult<void> x86_64::generate() {
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const FunctionDecl& fn : unit_.functions.top_level()) {
        TRY_VOID(emit_function(fn));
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
            emit_mov(Reg::Eax, 0);
        }
        emit_ret();
    }

    return CodeResult<void>::Ok();
}

// 每棵子树结束时，结果在 rax 中，rsp 恢复到进入这棵子树时的位置。
CodeResult<void> x86_64::emit_expr(ExprId id) {
    const auto& table = unit_.expressions;
    const Expr* root = table.get(id);
    if (!root) return make_error_code(EvalError::NullNode);
    if (root->kind == ExprKind::Integer) {
        emit_mov(Reg::Rax, root->integer_value);
        return CodeResult<void>::Ok();
    }

    // 当前只有整数常量运算。两种输出都保留除零和溢出诊断，0 也是合法结果。
    const auto value = TRY(eval::stack_eval(table, id, eval_ctx_));
    if (folding_ == ConstantFolding::Enabled) {
        emit_mov(Reg::Rax, value);
        return CodeResult<void>::Ok();
    }

    auto visitor = [this](const Expr& node, VisitEvent event) -> CodeResult<void> {
        switch (event) {
        case VisitEvent::Enter:
            if (node.kind == ExprKind::Integer) emit_mov(Reg::Rax, node.integer_value);
            break;
        case VisitEvent::Between:
            // 右子树会覆盖 rax，先保存左子树的结果。
            if (node.kind == ExprKind::Binary) emit_push(Reg::Rax);
            break;
        case VisitEvent::Leave:
            if (node.kind == ExprKind::Unary) return emit_unary(node.op);
            if (node.kind == ExprKind::Binary) {
                emit_mov(Reg::Rcx, Reg::Rax); // rhs
                emit_pop(Reg::Rax);           // lhs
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
    case TokenKind::Minus: emit_neg(Reg::Rax); break;
    case TokenKind::Tilde: emit(MInst::unary(Opcode::Not, Reg::Rax)); break;
    case TokenKind::Bang:
        emit_binop(Opcode::Test, Reg::Rax, Reg::Rax);
        emit(MInst::unary(Opcode::Sete, Reg::Al));
        emit(MInst::reg_reg(Opcode::Movzx, Reg::Eax, Reg::Al));
        break;
    default: return make_error_code(EvalError::InvalidOperator);
    }
    return CodeResult<void>::Ok();
}

// rax = lhs，rcx = rhs，保持减法、除法和取模的操作数顺序。
CodeResult<void> x86_64::emit_binary(TokenKind op) {
    switch (op) {
    case TokenKind::Plus:  emit_binop(Opcode::Add, Reg::Rax, Reg::Rcx); break;
    case TokenKind::Minus: emit_binop(Opcode::Sub, Reg::Rax, Reg::Rcx); break;
    case TokenKind::Star:  emit_binop(Opcode::Imul, Reg::Rax, Reg::Rcx); break;
    case TokenKind::Slash:
    case TokenKind::Modulo:
        emit_cqo(); // 将有符号被除数扩展到 rdx:rax。
        emit_idiv(Reg::Rcx); // 商在 rax，余数在 rdx。
        if (op == TokenKind::Modulo) emit_mov(Reg::Rax, Reg::Rdx);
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
            emit_ret();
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
} // namespace codegen
