#pragma once

#include "codegen/x86_64_instruction.hpp"
#include "eval/eval_context.hpp"
#include "result.hpp"
#include "units/translation.hpp"
#include "ir/operand.hpp"
#include "stack_frame.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>

namespace codegen {
enum class ConstantFolding : std::int8_t { Enabled, Disabled };

class x86_64 {
public:
    x86_64(const TranslationUnit& unit, std::ostream& out,
           ConstantFolding folding = ConstantFolding::Enabled)
        : unit_(unit), out_(out) {
        if (folding == ConstantFolding::Enabled) eval_ctx_.emplace();
    }

    CodeResult<void> generate();
    CodeResult<void> generate(const IRModule& module);

private:
    CodeResult<void> emit_function(const FunctionDecl& fn);
    CodeResult<void> emit_function(const IRFunction& fn);
    CodeResult<bool> emit_stmt(StmtId id);
    CodeResult<void> emit_expr(ExprId id);
    CodeResult<void> emit_unary(TokenKind op);
    CodeResult<void> emit_binary(TokenKind op);
    CodeResult<void> load_operand(
        const Operand& operand,
        Reg dst,
        const StackFrame& frame
    );

    void store_result(
        InstId id,
        Reg src,
        const StackFrame& frame
    );

    CodeResult<void> emit_inst(
        const IRFunction& fn,
        InstId id,
        const StackFrame& frame
    );
    void emit_prologue(std::size_t frame_size);
    void emit_epilogue();
    void emit_address(Reg base, std::int32_t disp);
    

    void emit(const MInst& inst);

    const TranslationUnit& unit_;
    std::ostream& out_;
    // 关闭折叠时不构造求值器的两个工作栈。
    std::optional<eval::EvalContext> eval_ctx_;
};
} // namespace codegen
