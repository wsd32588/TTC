#include "codegen/x86_64.hpp"
#include "codegen/x86_64_instruction.hpp"
#include "eval/evaluator.hpp"

namespace codegen {
void dump(std::ostream& os) {
    os << "line 1\n" << "line 2\n";
}

x86_64::x86_64(
    const FuncTable& functions,
    const StmtTable& statements,
    const ExprTable& expressions,
    std::ostream& out
) : functions_(functions), statements_(statements), expressions_(expressions), out_(out){}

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

CodeResult<void> x86_64::generate() {
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const FunctionDecl& fn : functions_.top_level()) {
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

CodeResult<void> x86_64::emit_expr(ExprId id) {
    const auto value = TRY(eval::eval_expr(expressions_, id));
    emit_mov(Reg::Eax, value);

    return CodeResult<void>::Ok();
}

CodeResult<bool> x86_64::emit_stmt(StmtId id) {
    const Stmt* value = statements_.get(id);

    if (!value) {
        return make_error_code(std::errc::invalid_argument);
    }

    switch (value->kind) {
        case StmtKind::Compound: {
            for (const auto& child : statements_.children(id)) {
                if (TRY(emit_stmt(child))) {
                    return CodeResult<bool>::Ok(true);
                }
            }
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Return: {
            if (value->expr.valid()) {
                TRY(emit_expr(value->expr));
            }
            emit_ret();
            break;
        }
        case StmtKind::Expression: {
            if (value->expr.valid()) {
                TRY(emit_expr(value->expr));
            }
            return CodeResult<bool>::Ok(false);
        }
    }
    return CodeResult<bool>::Ok(true);
}
}