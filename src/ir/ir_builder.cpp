#include "ir/ir_builder.hpp"
#include "lib/unsupported.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"
#include "ir/instruction.hpp"
#include "eval/evaluator.hpp"
#include "lower_integer_type.hpp"
#include "abi/mangle.hpp"
#include "sema/integer.hpp"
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

        if (inst.is_invalid()) {
            return std::make_error_code(std::errc::operation_canceled);
        }

        return CodeResult<Operand>::Ok({
            .result = inst,
            .kind = OperandKind::Result
        });
    }

    return std::make_error_code(std::errc::invalid_argument);
}

namespace {
struct LowerFrame {
    ExprId node;
    eval::EvalReach reach;
    eval::EvalStep step = eval::EvalStep::Enter;
    LabelId end_label{};
    SlotId result_slot{};
};

constexpr bool is_logical_binary(const Expr& node) noexcept {
    return node.kind == ExprKind::Binary &&
           (node.op == TokenKind::LogicalAnd || node.op == TokenKind::LogicalOr);
}

constexpr IntegerValue truncate_immediate(
    IntegerValue value,
    IRIntType type
) noexcept {
    switch (type) {
    case IRIntType::I32:
        return static_cast<IntegerValue>(static_cast<std::int32_t>(value));
    case IRIntType::U32:
        return static_cast<IntegerValue>(static_cast<std::uint32_t>(value));
    case IRIntType::I64:
    case IRIntType::U64:
        return value;
    }
    return value;
}

CodeResult<Operand> to_bool_operand(
    Operand value,
    TypeId expr_type,
    IRFunction& target
) {
    // Imm可以直接根据是否为 0 判断能不能消除
    if (value.kind == OperandKind::Immediate) {
        return CodeResult<Operand>::Ok(immediate(value.imm != 0));
    }
    const TypeId promoted = sema::integer_promotion(expr_type);
    // 非 Imm 的添加指令判断是否为 0
    const InstId cmp = target.append(
        IROpcode::CmpNe,
        value,
        immediate(0),
        TRY(lower_integer_type(promoted))
    );
    if (!cmp.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }
    return CodeResult<Operand>::Ok(result_of(cmp));
}

CodeResult<void> begin_logic_shortcut(
    TokenKind op,
    Operand lhs,
    IRFunction& target,
    LowerFrame& frame
) {
    const bool sc = (op == TokenKind::LogicalOr);
    const LabelId end_label = target.new_label();
    if (!end_label.valid()) {
        return std::make_error_code(std::errc::result_out_of_range);
    }
    const SlotId slot = target.add_local(ast::int_type);
    if (!slot.valid()) {
        return std::make_error_code(std::errc::result_out_of_range);
    }

    const InstId init = target.append(
        IROpcode::StoreSlot, immediate(sc ? 1 : 0), slot_of(slot), IRIntType::I32
    );
    if (!init.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }

    Operand cond = lhs;
    if (sc) {
        const InstId inv = target.append(IROpcode::LogicNot, lhs);
        if (!inv.valid()) {
            return std::make_error_code(std::errc::operation_canceled);
        }
        cond = result_of(inv);
    }
    const InstId br = target.append(IROpcode::BrZero, cond, label_of(end_label));
    if (!br.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }

    frame.end_label = end_label;
    frame.result_slot = slot;
    return CodeResult<void>::Ok();
}

CodeResult<Operand> finish_logic_shortcut(
    Operand rhs_bool,
    const LowerFrame& done,
    IRFunction& target
) {
    const InstId st = target.append(
        IROpcode::StoreSlot, rhs_bool, slot_of(done.result_slot), IRIntType::I32
    );
    if (!st.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }
    const InstId lb = target.append(IROpcode::Label, label_of(done.end_label));
    if (!lb.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }
    const InstId ld = target.append(
        IROpcode::LoadSlot, slot_of(done.result_slot), {}, IRIntType::I32
    );
    if (!ld.valid()) {
        return std::make_error_code(std::errc::operation_canceled);
    }
    return CodeResult<Operand>::Ok(result_of(ld));
}
} // namespace

CodeResult<Operand> IRBuilder::lower_expr(
    ExprId id,
    IRFunction& target,
    eval::EvalReach reach
) {
    values.clear();
    std::vector<LowerFrame> works;
    works.push_back(LowerFrame{.node = id, .reach = reach});

    while (!works.empty()) {
        LowerFrame& frame = works.back();
        const Expr* node = unit_.expressions.get(frame.node);
        if (!node) return std::make_error_code(std::errc::invalid_argument);

        switch (frame.step) {
        case eval::EvalStep::Enter:
            switch (node->kind) {
            case ExprKind::Integer:
                values.push_back(immediate(node->integer_value));
                works.pop_back();
                continue;
            case ExprKind::DeclRef:
                values.push_back(slot_of(slots_[node->declaration.index]));
                works.pop_back();
                continue;
            case ExprKind::Call:
                return std::make_error_code(std::errc::not_supported);
            case ExprKind::Unary: {
                frame.step = eval::EvalStep::AfterRhs;
                const auto child_reach = frame.reach;
                works.push_back(LowerFrame{.node = node->children.rhs, .reach = child_reach});
                continue;
            }
            case ExprKind::Binary: {
                frame.step = eval::EvalStep::AfterLhs;
                const auto child_reach = frame.reach;
                works.push_back(LowerFrame{.node = node->children.lhs, .reach = child_reach});
                continue;
            }
            default:
                return std::make_error_code(std::errc::invalid_argument);
            }

        case eval::EvalStep::AfterLhs: {
            if (!is_logical_binary(*node)) {
                frame.step = eval::EvalStep::AfterRhs;
                const auto child_reach = frame.reach;
                works.push_back(LowerFrame{.node = node->children.rhs, .reach = child_reach});
                continue;
            }

            if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
            const Operand lhs = TRY(as_value(values.back(), target));
            values.pop_back();

            if (lhs.kind == OperandKind::Immediate &&
                should_short_circuit(node->op, lhs.imm)) {
                values.push_back(immediate(lhs.imm != 0));
                works.pop_back();
                continue;
            }

            eval::EvalReach rhs_reach = frame.reach;
            if (lhs.kind != OperandKind::Immediate) {
                TRY_VOID(begin_logic_shortcut(node->op, lhs, target, frame));
                rhs_reach = eval::EvalReach::Conditional;
            }
            frame.step = eval::EvalStep::AfterRhs;
            works.push_back(LowerFrame{.node = node->children.rhs, .reach = rhs_reach});
            continue;
        }

        case eval::EvalStep::AfterRhs: {
            const LowerFrame done = frame;
            works.pop_back();

            const bool required =
                done.reach == eval::EvalReach::Always &&
                fold_mode_ == eval::EvalMode::Required;

            if (is_logical_binary(*node)) {
                if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
                const Operand rhs = TRY(as_value(values.back(), target));
                values.pop_back();

                const Operand rhs_bool = TRY(to_bool_operand(
                    rhs, unit_.expressions.type_of(node->children.rhs), target
                ));
                values.push_back(done.end_label.valid()
                    ? TRY(finish_logic_shortcut(rhs_bool, done, target))
                    : rhs_bool);
                continue;
            }

            InstId inst_id;
            const TypeId type = sema::operand_type(unit_.expressions, *node);
            if (node->kind == ExprKind::Unary) {
                if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
                // 目前只有整数，一元 + 沿用栈顶的立即数或结果引用。
                values.back() = TRY(as_value(values.back(), target));
                if (node->op == TokenKind::Plus) continue;
                if (fold_mode_ && values.back().kind == OperandKind::Immediate) {
                    const auto value = eval::eval_unary(type, node->op, values.back().imm);
                    if (value) {
                        values.back() = immediate(value.value());
                        continue;
                    }
                    if (required) return value.error();
                    if (value.error() != EvalError::Overflow &&
                        value.error() != EvalError::DivisionByZero) {
                        return value.error();
                    }
                }

                const auto op = lower_unary_op(node->op);
                if (op == IROpcode::InValid) return unsupported(node->op);
                inst_id = target.append(op, values.back(), {}, TRY(lower_integer_type(type)));
            } else if (node->kind == ExprKind::Binary) {
                if (values.size() < 2) return std::make_error_code(std::errc::invalid_argument);
                Operand rhs = values.back();
                values.pop_back();
                Operand lhs = values.back();

                rhs = TRY(as_value(rhs, target));
                if (node->op == TokenKind::Assign) {
                    if (lhs.kind != OperandKind::Slot) {
                        return make_error_code(std::errc::invalid_argument);
                    }
                    const TypeId slot_type = target.slot_type(lhs.slot);
                    const IRIntType ir_type = TRY(lower_integer_type(slot_type));
                    const InstId inst = target.append(
                        IROpcode::StoreSlot, rhs, lhs, ir_type
                    );
                    if (!inst.valid()) {
                        return make_error_code(std::errc::operation_canceled);
                    }
                    if (rhs.kind == OperandKind::Immediate) {
                        values.back() = immediate(truncate_immediate(rhs.imm, ir_type));
                    } else if (unit_.expressions.type_of(node->children.rhs) != slot_type) {
                        values.back() = TRY(as_value(lhs, target));
                    } else {
                        values.back() = rhs;
                    }
                    continue;
                }

                lhs = TRY(as_value(lhs, target));
                if (fold_mode_ &&
                    lhs.kind == OperandKind::Immediate &&
                    rhs.kind == OperandKind::Immediate) {
                    const auto value = eval::eval_binary(type, node->op, lhs.imm, rhs.imm);
                    if (value) {
                        values.back() = immediate(value.value());
                        continue;
                    }
                    if (required) return value.error();
                    if (value.error() != EvalError::Overflow &&
                        value.error() != EvalError::DivisionByZero) {
                        return value.error();
                    }
                }

                const auto op = lower_binary_op(node->op);
                if (op == IROpcode::InValid) return unsupported(node->op);
                inst_id = target.append(op, lhs, rhs, TRY(lower_integer_type(type)));
            } else {
                return std::make_error_code(std::errc::invalid_argument);
            }

            if (!inst_id.valid()) return std::make_error_code(std::errc::operation_canceled);
            values.back() = result_of(inst_id);
            continue;
        }
        }
    }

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

    if (node->kind == ExprKind::Unary && node->op == TokenKind::Bang) {
        return lower_jump(
            node->children.rhs,
            !jump_on_true,
            destination,
            target,
            reach
        );
    }

    if (is_logical_binary(*node)) {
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
        case StmtKind::While:
        case StmtKind::Do: {
            const auto& loop = value->while_data;
            const bool is_do = value->kind == StmtKind::Do;
            const LabelId entry = target.new_label();
            const LabelId condition = is_do ? target.new_label() : entry;
            const LabelId end = target.new_label();
            if (!entry.valid() || !condition.valid() || !end.valid()) {
                return std::make_error_code(std::errc::result_out_of_range);
            }

            auto emit_label = [&target](LabelId label) -> CodeResult<void> {
                if (!target.append(IROpcode::Label, label_of(label)).valid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
                return CodeResult<void>::Ok();
            };

            // while 从条件进入，do 从循环体进入。两者的 continue 都去检查条件。
            TRY_VOID(emit_label(entry));
            if (!is_do) {
                const auto exit = TRY(lower_jump(loop.condition, false, end, target));
                if (exit == JumpState::Always) {
                    TRY_VOID(emit_label(end));
                    return CodeResult<bool>::Ok(false);
                }
            }

            loops_.push_back({.break_target = end, .continue_target = condition});
            auto result = lower_stmt(loop.body, target);
            // 递归可能让 loops_ 扩容。返回后再取本层，并在传播错误之前出栈。
            const LoopContext context = loops_.back();
            loops_.pop_back();
            const bool terminated = TRY(result);

            if (is_do) {
                // 即使循环体不能顺序落到条件，continue 仍可能跳到这里。
                if (!terminated || context.has_continue) {
                    TRY_VOID(emit_label(condition));
                    TRY_VOID(lower_jump(loop.condition, true, entry, target));
                } else if (!context.has_break) {
                    // 循环体必定先执行，且所有路径都已返回。
                    return CodeResult<bool>::Ok(true);
                }
            } else if (!terminated) {
                if (!target.append(IROpcode::Jmp, label_of(condition)).valid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
            }

            TRY_VOID(emit_label(end));
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Break:
        case StmtKind::Continue: {
            if (loops_.empty()) return std::make_error_code(std::errc::invalid_argument);
            auto& loop = loops_.back();
            const bool is_break = value->kind == StmtKind::Break;
            const LabelId destination = is_break ? loop.break_target : loop.continue_target;
            if (!target.append(IROpcode::Jmp, label_of(destination)).valid()) {
                return std::make_error_code(std::errc::operation_canceled);
            }
            if (is_break) loop.has_break = true;
            else loop.has_continue = true;
            return CodeResult<bool>::Ok(true);
        }
        case StmtKind::For: {
            const auto& loop = value->for_data;
            if (loop.init.valid()) {
                TRY(lower_stmt(loop.init, target));
            }
            LabelId condition_label = target.new_label();
            LabelId step_label = target.new_label();
            LabelId end_label = target.new_label();
            if (condition_label.is_invalid() ||
                step_label.is_invalid() ||
                end_label.is_invalid()) {
                return std::make_error_code(std::errc::result_out_of_range);
            }
            
            const InstId cond = target.append(
                IROpcode::Label,
                label_of(condition_label)
            );
            if (cond.is_invalid()) {
                return std::make_error_code(std::errc::operation_canceled);
            }

            JumpState state = JumpState::Never;
            if (loop.condition.valid()) {
                state = TRY(lower_jump(
                    loop.condition, false, end_label, target
                ));
            }
            
            if (state == JumpState::Always) {
                const InstId end = target.append(
                    IROpcode::Label,
                    label_of(end_label)
                );
                if (end.is_invalid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }

                return CodeResult<bool>::Ok(false);
            }

            loops_.push_back({
                .break_target = end_label,
                .continue_target = step_label
            });

            auto result = lower_stmt(loop.body, target);
            const LoopContext context = loops_.back();
            loops_.pop_back();

            const bool terminated = TRY(result);
            if (!terminated || context.has_continue) {
                // 1. append Label step_label
                const InstId step = target.append(
                    IROpcode::Label,
                    label_of(step_label)
                );
                if (step.is_invalid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
                // 2. 如果存在 increment，调用 lower_expr()
                if (loop.increment.valid()) {
                    TRY(lower_expr(loop.increment, target));
                }

                const InstId jump = target.append(
                    IROpcode::Jmp,
                    label_of(condition_label)
                );
                if (jump.is_invalid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }
            }

            if (state == JumpState::Never && !context.has_break) {
                return CodeResult<bool>::Ok(true);
            }
            const InstId end = target.append(
                IROpcode::Label,
                label_of(end_label)
            );
            if (end.is_invalid()) {
                return std::make_error_code(std::errc::operation_canceled);
            }
            return CodeResult<bool>::Ok(false);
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
