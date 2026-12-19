#include "ir/ir_builder.hpp"

#include "ast/order.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"

#include <system_error>
#include <utility>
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

Operand IRBuilder::lower_expr(ExprId id, IRFunction& target) {
    values.clear();
    auto visitor = [this, &target](const Expr& node) -> CodeResult<void> {
        if (node.kind == ExprKind::Integer) {
            values.push_back(immediate(node.integer_value));
            return CodeResult<void>::Ok();
        }

        InstId inst_id;
        if (node.kind == ExprKind::Unary) {
            if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
            // 目前只有整数，一元 + 沿用栈顶的立即数或结果引用。
            if (node.op == TokenKind::Plus) return CodeResult<void>::Ok();
            inst_id = target.append(lower_unary_op(node.op), values.back());
        } else if (node.kind == ExprKind::Binary) {
            if (values.size() < 2) return std::make_error_code(std::errc::invalid_argument);
            const Operand rhs = values.back();
            values.pop_back();
            const Operand lhs = values.back();
            inst_id = target.append(lower_binary_op(node.op), lhs, rhs);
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

CodeResult<bool> IRBuilder::lower_stmt(StmtId id, IRFunction& target) {
    const Stmt* value = unit_.statements.get(id);
    if (!value) {
        return make_error_code(std::errc::invalid_argument);
    }

    switch (value->kind) {
        case StmtKind::Compound: {
            for (const auto& child : unit_.statements.children(id)) {
                if (TRY(lower_stmt(child, target))) {
                    return CodeResult<bool>::Ok(true);
                }
            }
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Expression: {
            if (value->expr.valid()) {
                if(lower_expr(value->expr, target).kind == OperandKind::Invalid) {
                    return CodeResult<bool>::Err(
                        std::make_error_code(
                            std::errc::result_out_of_range
                        )
                    );
                }
            }

            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Return: {
            InstId ret;
            if (value->expr.valid()) {
                const Operand result = lower_expr(value->expr, target);
                if (result.kind == OperandKind::Invalid) {
                    return std::make_error_code(std::errc::invalid_argument);
                }
                ret = target.append(IROpcode::Ret, result);
            } else {
                ret = target.append(IROpcode::RetNoValue);
            }
            if (!ret.valid()) {
                return std::make_error_code(std::errc::operation_canceled);
            }

            return CodeResult<bool>::Ok(true);
        }
    }

    return CodeResult<bool>::Err(std::make_error_code(
        std::errc::result_out_of_range
    ));
}

CodeResult<IRFunction> IRBuilder::lower_function(
    const FunctionDecl& fn
) {
    IRFunction function {};
    const bool terminated = TRY(lower_stmt(fn.body, function));

    if (terminated) {
        return CodeResult<IRFunction>::Ok(std::move(function));
    }

    // 只有 main 自然结束时隐式返回 0，其他函数不凭空生成返回值。
    const InstId ret = fn.name == "main"
        ? function.append(IROpcode::Ret, immediate(0))
        : function.append(IROpcode::RetNoValue);
    if (!ret.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }

    return CodeResult<IRFunction>::Ok(std::move(function));
}

CodeResult<IRModule> IRBuilder::lower_module() {
    IRModule module;
    for (const auto& func : unit_.functions.top_level()) {
        IRFunction fn = TRY(lower_function(func));
        std::vector<TypeId> types;
        for (const auto& param : unit_.functions.params(func)) {
            types.push_back(param.type);
        }
        fn.set_signature(func.name, func.return_type, types);
        module.add_function(std::move(fn));
    }

    return CodeResult<IRModule>::Ok(std::move(module));
}
