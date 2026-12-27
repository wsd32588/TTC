#pragma once

#include "ir/ir_module.hpp"
#include "units/translation.hpp"
#include "lib/result.hpp"
#include "eval/eval_context.hpp"
#include <optional>

#include <vector>

class IRBuilder {
public:
    explicit IRBuilder(
        const TranslationUnit& unit,
        std::optional<eval::EvalMode> fold_mode = std::nullopt
    )
        : unit_(unit), fold_mode_(fold_mode), slots_(unit.variables.size()){}

    // 整个翻译单元生成成功后才交付模块。函数名仍借用源码。
    CodeResult<IRModule> lower_module();

private:
    const TranslationUnit& unit_;
    std::optional<eval::EvalMode> fold_mode_;

    std::vector<Operand> values;
    std::vector<SlotId> slots_;
    CodeResult<bool> lower_stmt(StmtId id, IRFunction& target);
    // 成功时返回立即数或指令结果，遍历或追加指令失败时返回 Invalid。
    [[nodiscard]] CodeResult<Operand> lower_expr(ExprId id, IRFunction& target);
    [[nodiscard]] CodeResult<IRFunction> lower_function(const FunctionDecl& fn);
    IROpcode lower_unary_op(TokenKind op);
    IROpcode lower_binary_op(TokenKind op);
    [[nodiscard]]
    CodeResult<Operand> as_value(
        Operand operand,
        IRFunction& target
    );
};
