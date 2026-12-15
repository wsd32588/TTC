#pragma once

#include <ostream>
#include "result.hpp"
#include "codegen/x86_64_instruction.hpp"
#include "ast/expr.hpp"
#include "ast/stmt.hpp"
#include "ast/func.hpp"

namespace codegen {
class x86_64 {
public:
    x86_64(
        const FuncTable& functions,
        const StmtTable& statements,
        const ExprTable& expressions,
        std::ostream& out
    );

    CodeResult<void> generate();
private:
    CodeResult<void> emit_function(const FunctionDecl& fn);
    CodeResult<bool> emit_stmt(StmtId id);
    CodeResult<void> emit_expr(ExprId id);
    void emit(const MInst& inst);
    void emit_mov(Reg dst, std::int64_t imm);
    void emit_mov(Reg dst, Reg src);
    void emit_binop(Opcode op, Reg dst, Reg src);
    void emit_push(Reg r);
    void emit_pop(Reg r);
    void emit_ret();

    const FuncTable& functions_;
    const StmtTable& statements_;
    const ExprTable& expressions_;
    std::ostream& out_;
};
}