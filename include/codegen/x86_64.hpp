#pragma once

#include "codegen/x86_64_instruction.hpp"
#include "eval/eval_context.hpp"
#include "result.hpp"
#include "units/translation.hpp"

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

private:
    CodeResult<void> emit_function(const FunctionDecl& fn);
    CodeResult<bool> emit_stmt(StmtId id);
    CodeResult<void> emit_expr(ExprId id);
    CodeResult<void> emit_unary(TokenKind op);
    CodeResult<void> emit_binary(TokenKind op);

    void emit(const MInst& inst);

    const TranslationUnit& unit_;
    std::ostream& out_;
    // 关闭折叠时不构造求值器的两个工作栈。
    std::optional<eval::EvalContext> eval_ctx_;
};
} // namespace codegen
