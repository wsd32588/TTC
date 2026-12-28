#include "ir/ir_builder.hpp"
#include "lib/unsupported.hpp"

#include "ast/order.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"
#include "ir/instruction.hpp"
#include "eval/evaluator.hpp"
#include "lower_integer_type.hpp"
#include "abi/mangle.hpp"
#include "sema/operand_type.hpp"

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

[[nodiscard]]
CodeResult<Operand> IRBuilder::as_value(
    Operand operand,
    IRFunction& target
) {
    if (operand.kind == OperandKind::Immediate ||
        operand.kind == OperandKind::Result) {
        return CodeResult<Operand>::Ok(operand);
    }

    if (operand.kind == OperandKind::Slot) {
        const TypeId type = target.slot_type(operand.slot);
        const SlotId slot = operand.slot;
        const Operand source{
            .slot = slot,
            .kind = OperandKind::Slot
        };

        const InstId inst = target.append(
            IROpcode::LoadSlot,
            source, {},
            TRY(lower_integer_type(type)
        ));

        return CodeResult<Operand>::Ok({
            .result = inst,
            .kind = OperandKind::Result
        });
    }

    return std::make_error_code(std::errc::invalid_argument);
}

CodeResult<Operand> IRBuilder::lower_expr(
    ExprId id,
    IRFunction& target,
    eval::EvalReach reach
) {
    values.clear();
    const bool required =
        reach == eval::EvalReach::Always &&
        fold_mode_ == eval::EvalMode::Required;
    auto visitor = [this, &target, required](ExprId, const Expr& node) -> CodeResult<void> {
        if (node.kind == ExprKind::Integer) {
            values.push_back(immediate(node.integer_value));
            return CodeResult<void>::Ok();
        }

        InstId inst_id;
        const TypeId type =
            sema::operand_type(unit_.expressions, node);
        if (node.kind == ExprKind::Unary) {
            if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
            // 目前只有整数，一元 + 沿用栈顶的立即数或结果引用。
            values.back() = TRY(as_value(values.back(), target));
            if (node.op == TokenKind::Plus) return CodeResult<void>::Ok();
            if (fold_mode_ && values.back().kind == OperandKind::Immediate) {
                const auto value = eval::eval_unary(type, node.op, values.back().imm);
                if (value) {
                    values.back() = immediate(value.value());
                    return CodeResult<void>::Ok();
                }

                if (required) {
                    return value.error();
                }

                if (value.error() != EvalError::Overflow &&
                    value.error() != EvalError::DivisionByZero) {
                    return value.error();
                }
            }

            const auto op = lower_unary_op(node.op);
            if (op == IROpcode::InValid) return unsupported(node.op);
            inst_id = target.append(op, values.back(), {}, TRY(lower_integer_type(type)));
        } else if (node.kind == ExprKind::Binary) {
            if (values.size() < 2) return std::make_error_code(std::errc::invalid_argument);
            Operand rhs = values.back();
            values.pop_back();
            Operand lhs = values.back();

            rhs = TRY(as_value(rhs, target));
            if (node.op == TokenKind::Assign) {
                if (lhs.kind != OperandKind::Slot) {
                    return make_error_code(std::errc::invalid_argument);
                }
                const InstId inst = target.append(
                    IROpcode::StoreSlot,
                    rhs,  // 要写入的值
                    lhs,  // 写入的位置
                    TRY(lower_integer_type(target.slot_type(lhs.slot)))
                );

                if (!inst.valid()) {
                    return make_error_code(std::errc::operation_canceled);
                }
                
                values.back() = rhs;

                return CodeResult<void>::Ok();
            }
            lhs = TRY(as_value(lhs, target));
            if (fold_mode_ &&
                lhs.kind == OperandKind::Immediate &&
                rhs.kind == OperandKind::Immediate) {
                const auto value = eval::eval_binary(type, node.op, lhs.imm, rhs.imm);

                if (value) {
                    values.back() = immediate(value.value());
                    return CodeResult<void>::Ok();
                }

                if (required) {
                    return value.error();
                }

                if (value.error() != EvalError::Overflow &&
                    value.error() != EvalError::DivisionByZero) {
                    return value.error();
                }
            }

            const auto op = lower_binary_op(node.op);
            if (op == IROpcode::InValid) return unsupported(node.op);
            inst_id = target.append(op, lhs, rhs, TRY(lower_integer_type(type)));
        }  else if (node.kind == ExprKind::DeclRef) {
            const SlotId slot = slots_[node.declaration.index];
            values.push_back(slot_of(slot));
            return CodeResult<void>::Ok();
        } else {
            return std::make_error_code(std::errc::invalid_argument);
        }

        // 让 traverse_ast 立即停止，避免后续指令引用无效编号。
        if (!inst_id.valid()) return std::make_error_code(std::errc::operation_canceled);
        values.back() = result_of(inst_id);
        return CodeResult<void>::Ok();
    };

    const auto status = traverse_ast<TraversalOrder::PostOrder>(unit_.expressions, id, visitor);
    if (!status) return status.error();
    if (values.size() != 1) return std::make_error_code(std::errc::invalid_argument);

    return as_value(values.back(), target);
}

constexpr JumpState merge_jump(
    bool direct,
    JumpState lhs,
    JumpState rhs
) noexcept {
    switch (lhs) {
        case JumpState::Always: {
            return direct
                ? JumpState::Always
                : JumpState::Never;
        }
        case JumpState::Never: {
            return rhs;
        }
        case JumpState::Maybe: {
            if (direct && rhs == JumpState::Always) {
                return rhs;
            }
            if (!direct && rhs == JumpState::Never) {
                return rhs;
            }

            return JumpState::Maybe;
        }
    }
    return JumpState::Maybe;
}

CodeResult<JumpState> IRBuilder::lower_jump(
    ExprId id,
    bool jump_on_true,
    LabelId destination,
    IRFunction& target,
    eval::EvalReach reach
) {
    const Expr* node = unit_.expressions.get(id);

    if (!node) {
        return make_error_code(std::errc::invalid_argument);
    }

    if (node->op == TokenKind::LogicalAnd || node->op == TokenKind::LogicalOr) {
    // 离散数学的“吸收元”：撞上这个值，当前运算符就直接定局
        const bool sc = (node->op == TokenKind::LogicalOr); // || 是 true，&& 是 false

        if (jump_on_true == sc) {
            // 情况 A：定局方向和调用方想跳的方向一致 -> 命中就直接跳 target
            const auto lhs = TRY(lower_jump(
                node->children.lhs, sc, destination, target, reach
            ));
            if (lhs == JumpState::Always) {
                return CodeResult<JumpState>::Ok(JumpState::Always); // rhs 死代码
            }

            const auto rhs_reach = lhs == JumpState::Never
                ? reach
                : eval::EvalReach::Conditional;
            const auto rhs = TRY(lower_jump(node->children.rhs, jump_on_true,destination, target, rhs_reach));
            return CodeResult<JumpState>::Ok(merge_jump(true, lhs, rhs));
        }

        // 情况 B：定局方向和调用方相反 -> 命中就跳过 rhs，直接落到下一条指令
        const LabelId fallthrough = target.new_label();
        if (fallthrough.is_invalid()) {
            return make_error_code(std::errc::result_out_of_range);
        }
        const auto lhs = TRY(lower_jump(
            node->children.lhs, sc, fallthrough, target, reach
        ));
        if (lhs == JumpState::Always) {
            /* emit_label(fallthrough); */
            const InstId label = target.append(
                IROpcode::Label, label_of(fallthrough));
            if (!label.valid()) {
                return make_error_code(std::errc::operation_canceled);
            }
            return CodeResult<JumpState>::Ok(JumpState::Never); // rhs 跳过，且绝不跳 destination
        }

        const auto rhs_reach = lhs == JumpState::Never
            ? reach
            : eval::EvalReach::Conditional;
        const auto rhs = TRY(lower_jump(node->children.rhs,jump_on_true, destination, target, rhs_reach));
        /* emit_label(fallthrough); */
        const InstId label = target.append(
            IROpcode::Label, label_of(fallthrough));
        if (!label.valid()) {
            return make_error_code(std::errc::operation_canceled);
        }
        return CodeResult<JumpState>::Ok(merge_jump(false, lhs, rhs));
    }

    Operand condition = TRY(lower_expr(id, target, reach));
    JumpState state = JumpState::Maybe;
    if (condition.kind == OperandKind::Immediate) {
        const bool truth = condition.imm != 0;

        if (truth != jump_on_true) {
            return CodeResult<JumpState>::Ok(JumpState::Never);
        }

        state = JumpState::Always;
        condition = immediate(0);
    } else if (jump_on_true) {
        const InstId inv = target.append(
            IROpcode::LogicNot, condition
        );

        if (!inv.valid()) {
            return make_error_code(std::errc::operation_canceled);
        }

        condition = result_of(inv);
    }
    const InstId if_label = target.append(
        IROpcode::BrZero,
        condition,
        label_of(destination)
    );

    if (!if_label.valid()) {
        return make_error_code(std::errc::operation_canceled);
    }
    return CodeResult<JumpState>::Ok(state);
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
                if(TRY(lower_expr(value->expr, target)).kind == OperandKind::Invalid) {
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
                const Operand result = TRY(lower_expr(value->expr, target));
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
        case StmtKind::Declaration: {
            const auto& decl = value->decl;
            const VarDecl* var = unit_.variables.get(decl.declaration);
            if (!var) {
                return std::make_error_code(std::errc::invalid_argument);
            }
            
            const SlotId slot = target.add_local(var->type);

            if (!slot.valid()) {
                return make_error_code(std::errc::result_out_of_range);
            }

            slots_[decl.declaration.index] = slot;

            if (decl.initializer.valid()) {
                const Operand result = TRY(lower_expr(decl.initializer, target));

                const InstId store = target.append(
                    IROpcode::StoreSlot,
                    result,
                    slot_of(slot),
                    TRY(lower_integer_type(var->type))
                );

                if (!store.valid()) {
                    return make_error_code(std::errc::operation_canceled);
                }
            }
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::If: {
            const LabelId false_end = target.new_label();
            if (!false_end.valid()) {
                return make_error_code(std::errc::result_out_of_range);
            }
            const auto& branch = value->if_data;
            TRY_VOID(lower_jump(
                branch.condition,
                false,
                false_end, target
            ));
            
            const bool then_terminated =
                TRY(lower_stmt(branch.then_branch, target));

            LabelId end_label{};
            if (branch.else_branch.valid() && !then_terminated) {
                end_label = target.new_label();
                if (!end_label.valid()) {
                    return std::make_error_code(std::errc::result_out_of_range);
                }

                InstId inst = target.append(IROpcode::Jmp, label_of(end_label));
                if (!inst.valid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
            }
            const InstId label = target.append(
                IROpcode::Label,
                label_of(false_end)
            );

            if (!label.valid()) {
                return std::make_error_code(std::errc::operation_canceled);
            }

            bool else_terminated = false;

            if (branch.else_branch.valid()) {
                else_terminated = TRY(lower_stmt(branch.else_branch, target));
            }

            if (end_label.valid()) {
                const InstId end = target.append(
                    IROpcode::Label,
                    label_of(end_label)    
                );

                if (!end.valid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
            }
            return CodeResult<bool>::Ok(then_terminated && else_terminated);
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
    const auto params = unit_.functions.params(fn);
    for (size_t i = 0; i < params.size(); ++i) {
        slots_[params[i].index] = SlotId{static_cast<std::uint32_t>(i)};
    }
    std::vector<TypeId> types;
    for (const VarDeclId id : unit_.functions.params(fn)) {
        const auto* param = unit_.variables.get(id);

        if (!param) {
            return std::make_error_code(std::errc::invalid_argument);
        }

        types.push_back(param->type);
    }

    const bool is_main =
        fn.name == "main" &&
        fn.namespace_id == unit_.namespaces.global();

    std::string name{fn.name};
    if (unit_.language == Language::CXX && !is_main) {
        name = TRY(mangle_function(fn, unit_.namespaces, unit_.types, types));
    }

    function.set_signature(name, fn.return_type, types);
    const bool terminated = TRY(lower_stmt(fn.body, function));

    if (terminated) {
        return CodeResult<IRFunction>::Ok(std::move(function));
    }

    // 只有 main 自然结束时隐式返回 0，其他函数不凭空生成返回值。
    const InstId ret = is_main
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
        module.add_function(std::move(fn));
    }

    return CodeResult<IRModule>::Ok(std::move(module));
}
