/**
 * @file operand_type.hpp
 * @brief 从子表达式类型重新推导一元/二元算术运算的操作数（计算）类型。
 *
 * operand_type 不读取节点自身的 type_of(node)，而是按 ExprKind 从子节点
 * 类型推导：Unary 返回操作数类型的整数提升，Binary 返回两操作数类型的
 * 通常算术转换。这样把 Parser 保存的“表达式结果类型”与求值器/IRBuilder
 * 使用的“按什么类型计算”分开：例如比较/逻辑表达式的结果类型固定为 int，
 * 但操作数在提升后的公共类型上计算；赋值节点的结果类型是左值类型，而
 * 本函数仍返回通常算术转换类型（调用方按用途决定是否使用）。
 *
 * @par 数据所有权
 * 只读借用 ExprTable 与其中的节点；不缓存、不分配、不修改 AST。
 *
 * @par 与其他模块的关系
 * - Parser：把表达式结果类型写入 ExprTable（如关系/相等/逻辑固定为
 *   int），但不插入转换节点，也不保存计算类型。
 * - eval/evaluator.cpp：eval_expr/stack_eval/fold 路径用本函数决定
 *   eval_unary/eval_binary 的分派类型。
 * - ir/ir_builder.cpp：lower_expr 用本函数决定生成 IR 指令的整数宽度。
 * - sema/integer.hpp：提供整数提升和通常算术转换规则。
 *
 * @par 设计约束
 * - 只处理 Unary 和 Binary；Integer/DeclRef/Call 等返回无效 TypeId，由
 *   调用方自行处理叶子。
 * - 对 `!` 一元运算返回的是操作数提升后的类型，不是 `!` 的 int 结果类型；
 *   eval_unary 的 Bang 分支不依赖该类型，IRBuilder 则把返回类型用作一元
 *   指令（包括 LogicNot）的 int_type（见 src/ir/ir_builder.cpp）。
 * - 赋值 Binary(Assign) 也按通常算术转换返回；当前常量折叠要求左右操作数
 *   均为 Integer 节点，而赋值左值通常是 DeclRef，因此不会被折叠，IRBuilder
 *   对 Assign 也走独立分支、不使用本函数的返回类型。
 * - 不验证节点编号或表一致性；调用方需保证 node 与 table 来自同一翻译单元。
 * - 返回无效 TypeId 表示“当前运算不适合按整数处理”；是否报错由调用方决定。
 */
#pragma once
#include "ast/id.hpp"
#include "ast/expr.hpp"
#include "sema/integer.hpp"

namespace sema{
/**
 * @brief 推导节点运算时的操作数/计算类型。
 * @param table 表达式表；只读借用，子节点类型从 table.type_of() 读取。
 * @param node 表达式节点引用；其子节点编号必须与 table 一致。
 * @return Unary: integer_promotion(type_of(rhs))；Binary:
 *         usual_arithmetic_conversion(type_of(lhs), type_of(rhs))；
 *         其他 kind 或转换失败时返回无效 TypeId。
 *
 * @pre node 是有效 Expr 引用；函数不校验 ExprId 是否在 table 范围内。
 * @post 不修改 table 或 node。
 *
 * @par Algorithm
 * 按 node.kind 分派：
 * - Unary：读取 node.children.rhs 的结果类型并做整数提升；
 * - Binary：读取左右子节点的结果类型并做通常算术转换；
 * - 其他：返回 TypeId{}。
 * 本函数不读取 node.op，也不读取 node 自身的结果类型。
 *
 * @note 结果表示“操作数按什么类型参与运算”，不是表达式结果类型。例如
 *       unsigned char + unsigned char 的结果类型是 int，这里返回 int；
 *       long < long 的结果类型是 int，这里返回 long。
 * @warning 对 Unary 的 `!` 当前返回操作数提升类型而非 int；需要结果类型时
 *          应读取 table.type_of(node_id)，不要使用本函数。
 * @see sema::integer_promotion, sema::usual_arithmetic_conversion
 */
inline TypeId operand_type(
    const ExprTable& table,
    const Expr& node
) noexcept {
    switch (node.kind) {
    case ExprKind::Unary:
        return sema::integer_promotion(
            table.type_of(node.children.rhs)
        );

    case ExprKind::Binary:
        return sema::usual_arithmetic_conversion(
            table.type_of(node.children.lhs),
            table.type_of(node.children.rhs)
        );

    default:
        return {};
    }
}
}
