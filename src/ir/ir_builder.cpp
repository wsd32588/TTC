#include "ir/ir_builder.hpp"

#include "ast/order.hpp"
#include "ir/function.hpp"

#include <system_error>
#include <vector>

IROpcode IRBuilder::lower_unary_op(TokenKind op) {
    switch (op) {
#define TOIRCODE(token, ir) \
    case TokenKind::token: return IROpcode::ir;
#include "def/ir_unary.def"
#undef TOIRCODE
        default:
            return IROpcode::InValid;
    }
}

IROpcode IRBuilder::lower_binary_op(TokenKind op) {
    switch (op) {
#define TOIRCODE(token, ir) \
    case TokenKind::token: return IROpcode::ir;
#include "def/ir_binary.def"
#undef TOIRCODE
        default:
            return IROpcode::InValid;
    }
}

Operand IRBuilder::lower_expr(ExprId id) {
    std::vector<Operand> values;
    auto visitor = [this, &values](const Expr& node) -> CodeResult<void> {
        if (node.kind == ExprKind::Integer) {
            values.push_back(immediate(node.integer_value));
            return CodeResult<void>::Ok();
        }

        InstId inst_id;
        if (node.kind == ExprKind::Unary) {
            if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
            // 目前只有整数，一元 + 沿用栈顶的立即数或结果引用。
            if (node.op == TokenKind::Plus) return CodeResult<void>::Ok();
            inst_id = function_.append(lower_unary_op(node.op), values.back());
        } else if (node.kind == ExprKind::Binary) {
            if (values.size() < 2) return std::make_error_code(std::errc::invalid_argument);
            const Operand rhs = values.back();
            values.pop_back();
            const Operand lhs = values.back();
            inst_id = function_.append(lower_binary_op(node.op), lhs, rhs);
        } else {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // 让 traverse_ast 立即停止，避免后续指令引用无效编号。
        if (!inst_id.valid()) return std::make_error_code(std::errc::operation_canceled);
        values.back() = result_of(inst_id);
        return CodeResult<void>::Ok();
    };

    const auto status = traverse_ast<TraversalOrder::PostOrder>(unit_.expressions, id, visitor);
    if (!status || values.size() != 1) return {};
    return values.back();
}
