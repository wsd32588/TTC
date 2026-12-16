#pragma once

#include "codegen/x86_64_instruction.hpp"
#include "eval/eval_context.hpp"
#include "result.hpp"
#include "units/translation.hpp"

#include <iosfwd>

namespace codegen {
enum class ConstantFolding { Enabled, Disabled };

class x86_64 {
public:
    x86_64(const TranslationUnit& unit, std::ostream& out,
           ConstantFolding folding = ConstantFolding::Enabled)
        : unit_(unit), out_(out), folding_(folding) {}

    CodeResult<void> generate();

private:
    CodeResult<void> emit_function(const FunctionDecl& fn);
    CodeResult<bool> emit_stmt(StmtId id);
    CodeResult<void> emit_expr(ExprId id);
    CodeResult<void> emit_unary(TokenKind op);
    CodeResult<void> emit_binary(TokenKind op);

    void emit(const MInst& inst);
    void emit_mov(Reg dst, std::int64_t imm);
    void emit_mov(Reg dst, Reg src);
    void emit_idiv(Reg r);
    void emit_cqo();
    void emit_neg(Reg r);
    void emit_binop(Opcode op, Reg dst, Reg src);
    void emit_push(Reg r);
    void emit_pop(Reg r);
    void emit_ret();

    const TranslationUnit& unit_;
    std::ostream& out_;
    ConstantFolding folding_;
    eval::EvalContext eval_ctx_;
};
} // namespace codegen
