#pragma once

#include "ir/instruction.hpp"
#include "units/translation.hpp"
#include "result.hpp"

class IRFunction;

class IRBuilder {
public:
    IRBuilder(const TranslationUnit& unit, IRFunction& function) noexcept
        : unit_(unit), function_(function) {}

    // 成功时返回立即数或指令结果，遍历或追加指令失败时返回 Invalid。
    [[nodiscard]] Operand lower_expr(ExprId id);
    [[nodiscard]] CodeResult<void> lower_function(const FunctionDecl& fn);

private:
    const TranslationUnit& unit_;
    IRFunction& function_;

    CodeResult<bool> lower_stmt(StmtId id);

    IROpcode lower_unary_op(TokenKind op);
    IROpcode lower_binary_op(TokenKind op);
};
