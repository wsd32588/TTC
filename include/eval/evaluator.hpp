/**
 * @file evaluator.hpp
 * @brief 整数常量表达式求值、显式栈求值与原地 AST 折叠的公共接口。
 *
 * 提供三条用途不同的路径：
 * - eval_expr：递归求值，只支持 Integer/Unary/Binary，适合小树；不受
 *   EvalContext/EvalMode 控制，溢出/除零立即报错，逻辑运算在左操作数
 *   决定结果时短路。
 * - stack_eval：用调用方提供的 EvalContext 显式栈求值，语义与 eval_expr
 *   一致，但不受宿主递归深度限制；DeclRef/Call 等非常量节点报
 *   InvalidExpression。
 * - fold_expr：原地折叠表达式表，自底向上把可求值的 Unary/Binary 节点
 *   改写为 Integer 节点；逻辑短路节点也可能被直接改写；Integer/DeclRef/
 *   Call 保持原样。是否折叠以及遇到算术错误时是否回退取决于 EvalMode 和
 *   EvalReach。
 *
 * 另有按具体 C++ 类型和按 TypeId 分派的两组 eval_binary/eval_unary，供
 * evaluator 自身、IRBuilder 和测试使用。
 *
 * @par 数据所有权
 * 所有函数只借用调用方提供的 ExprTable/ExprId；fold_expr 通过
 * ExprTable::replace_with_integer 原地改写节点表，不新增/删除节点，
 * 也不拥有表。IntegerValue 是 64 位无符号位模式（lib/integer_value.hpp），
 * 不是 C 的 int64_t 值；负值以二进制补码形式保存，具体宽度由节点类型
 * 解释。
 *
 * @par 与其他模块的关系
 * - sema/operand_type.hpp 与 sema/integer.hpp：决定每个节点按什么整数
 *   类型求值/比较。
 * - eval/arithmetic.hpp：有符号运算与除/余的溢出/除零检查。
 * - ExprTable（ast/expr.hpp）：提供节点读取、连续后序区间和原地替换；
 *   fold_expr 只在 Integer 子节点已就绪时替换 Unary/Binary。
 * - ir/ir_builder.cpp：使用 eval_binary/eval_unary 及 EvalMode/EvalReach
 *   进行 IR 级常量折叠和短路降级；IRBuilder 的低级表达式遍历与
 *   stack_eval 共用 EvalStep 状态约定。
 * - Parser：已经保存各表达式结果类型，求值器按 operand_type 重新推导
 *   计算类型，不依赖 Parser 插入转换节点。
 *
 * @par 设计约束
 * - 只处理整数表达式；没有浮点、指针、赋值或用户函数调用求值。
 * - 求值不改变 ExprTable 中已有编号/节点关系；唯一例外是 fold_expr 的
 *   显式原地折叠。替换只把节点变成 Integer 并保持原 ExprId。
 * - Call 可能有副作用且返回值只有运行期才知道，DeclRef 的值取决于运行时
 *   变量状态，因此两者都不能被常量折叠成整数；fold_expr 可以遍历它们
 *   但不能改写，求值路径遇到它们返回错误或保留节点。
 * - 整数位模式按 TypeId 解释：相同 IntegerValue 在不同 TypeId 下可能表示
 *   不同的有符号/无符号值；结果以 IntegerValue 返回，符号解释由类型决定。
 * - 不含源码位置；错误由 CodeResult/std::error_code 返回，位置由调用方
 *   诊断补充。
 */
#pragma once

#include "eval_context.hpp"
#include "eval_error.hpp"
#include "lexer/token.hpp"

#include <cstdint>

class ExprTable;

namespace eval {


/// 64 位有符号整数别名；当前仓库中没有调用者，求值器实际使用
/// IntegerValue（uint64_t 位模式）。
using Value = std::int64_t;

/**
 * @brief 递归求值一个整数常量表达式。
 * @param table 表达式表；只读借用，生命周期需覆盖调用。
 * @param root 表达式根编号。
 * @return 成功返回 IntegerValue 位模式；失败返回 EvalError。
 *
 * @pre root 属于 table 的编号空间；不要求整棵子树在表中连续。
 * @post 不修改 table，不读取/修改 EvalContext；递归深度与表达式高度成正比。
 *
 * @par Algorithm
 * - Integer：直接返回 integer_value。
 * - Unary：递归求 rhs，再按 operand_type 推导计算类型并调用 eval_unary。
 * - Binary：递归求 lhs；若 should_short_circuit(op, lhs) 成立，直接返回
 *   lhs!=0（结果为 1 或 0）且不求 rhs；否则求 rhs，按 operand_type 调用
 *   eval_binary。
 * - DeclRef/Call：返回 InvalidExpression（不是编译期常量）；其他无效节点
 *   返回 InvalidExpression，编号不存在返回 NullNode。
 *
 * @note 逻辑短路在求值器层完成；`0 && (1/0)` 返回 0，`1 || (1/0)` 返回 1，
 *       与 C 语义一致。
 * @warning 递归实现会在非常深的表达式上耗尽宿主调用栈；深层输入请用
 *          stack_eval。左子树错误会立即返回，右子树不再求值。
 * @par Complexity
 * 时间 O(节点数)，空间 O(树高)（宿主调用栈）。
 * @see stack_eval, fold_expr
 */
[[nodiscard]] CodeResult<IntegerValue> eval_expr(
    const ExprTable& table,
    ExprId root
) noexcept;

/**
 * @brief 使用显式栈和调用方可复用的 EvalContext 求值整数表达式。
 * @param table 只读表达式表。
 * @param root 根表达式编号。
 * @param ctx 调用方拥有的工作区；返回前清空 work/values。
 * @return 成功返回 IntegerValue 位模式；失败返回 EvalError。
 *
 * @pre ctx 未在别处同时使用；进入时两栈应为空（调用方复用前一次求值的结果）。
 * @post 无论成功失败，work/values 都已清空；ctx.stage/mode 不被修改。
 * @post 不修改 table。
 *
 * @par Algorithm
 * 使用三阶段显式栈（Enter/AfterLhs/AfterRhs），不依赖 C++ 递归栈：
 * - Enter：叶子产生值或报错；Unary 压入操作数；Binary 先压入左子树。
 * - AfterLhs：逻辑运算在 lhs 已求值且短路时把 values 顶替换为 lhs!=0，
 *   返回 Never 跳过右子树；否则按当前 reach 压入右子树。
 * - AfterRhs：Unary 弹出并替换操作数值；Binary 弹出 rhs 与 lhs 并压回结果；
 *   叶子直接取值。
 * values 保存已完成子树的整数位模式；成功结束时恰好剩下一个根结果。
 *
 * @note 语义与 eval_expr 相同（含短路、溢出/除零报错），但 DeclRef/Call 在
 *       这里由完成回调统一报告 InvalidExpression；显式栈使深层树不会耗尽
 *       宿主调用栈。
 * @par Complexity
 * 时间 O(节点数)，额外空间 O(树高)（work 与 values 均复用 ctx 容量）。
 * @see eval_expr, fold_expr, EvalContext
 */
[[nodiscard]] CodeResult<IntegerValue> stack_eval(
    const ExprTable& table,
    ExprId root,
    EvalContext& ctx
) noexcept;

/**
 * @brief 原地折叠表达式表中的常量节点，不新增/删除节点。
 * @param table 表达式表；会被原地修改。
 * @param root 根表达式编号。
 * @param ctx 工作区与策略；ctx.mode 决定严格程度；慢路径返回前清空两栈。
 * @return 成功返回是否有任意节点被替换（bool）；错误时返回 EvalError，
 *         之前已经完成的子树折叠保留。
 *
 * @pre root 属于 table；调用方不与其他修改同一 ExprTable 的操作并发。
 * @post 成功时：可折叠的 Unary/Binary 节点变为 Integer 节点并保持原 ExprId；
 *       逻辑短路节点可能被 try_fold_short_circuit 直接替换；其余节点（含
 *       Integer/DeclRef/Call）保持不变。失败时部分折叠可能已经发生，但节点
 *       编号和表结构仍合法。
 * @post 除 AST 原地改写外不修改其他状态；连续后序快速路径不访问 ctx 的栈。
 *
 * @par Algorithm
 * 1. 若根节点的 Expr::first 有效，则整棵子树是连续、无短路的算术后序
 *    区间：从 first.index 到 root.index 顺序调用 try_fold_node。该区间
 *    不包含逻辑运算/调用，所有操作数都必然执行，因此不需要 reach。
 * 2. 否则用显式栈按子节点编号遍历（Enter/AfterLhs/AfterRhs 后序）：
 *    - 逻辑运算在左子树完成后，若 lhs 为 Integer 且短路，调用
 *      try_fold_short_circuit 原地替换该逻辑节点并跳过右子树；
 *    - 若 lhs 不是 Integer，右子树标记为 Conditional，子树内按
 *      Opportunistic 处理算术异常；
 *    - 子节点先折叠；父 Unary/Binary 只有在操作数都成为 Integer 后才可
 *      替换（try_fold_node 重新检查子节点种类）。
 * 3. try_fold_node 用 sema::operand_type 取得计算类型并调用 eval_binary/
 *    eval_unary。Required 时算术错误向上返回；Opportunistic 时仅
 *    Overflow/DivisionByZero 回退为保留原节点，其他错误仍返回。
 *
 * @par AST 归属与生命周期
 * 表由调用方拥有；本函数不复制节点、不回收旧节点。被替换节点的旧子节点
 * 仍在表中，但不再从父节点可达。现有 ExprId 始终有效；折叠会覆盖节点
 * 内容（replace_with_integer），不要在此期间保存指向 Expr 的指针/span。
 *
 * @note 成功时返回是否有节点被替换；报错前已经完成的子树折叠会保留。
 *       该函数幂等：对已全为 Integer 的树再次调用返回 false。
 * @warning 失败时不回滚已完成的子树折叠；若调用方不能接受部分折叠，需要
 *          自行决定是否丢弃/重建表达式表。Call/DeclRef 永远不会被替换。
 * @see eval_expr, stack_eval, EvalMode, EvalReach
 */
[[nodiscard]] CodeResult<bool> fold_expr(
    ExprTable& table,
    ExprId root,
    EvalContext& ctx
) noexcept;

/**
 * @brief 按具体 C++ 整数类型 T 计算二元运算。
 * @tparam T 已按表达式计算类型选定的整数类型（不含 bool）。
 * @param op 二元运算符的 TokenKind。
 * @param lhs 左操作数，已转换为 T。
 * @param rhs 右操作数，已转换为 T。
 * @return 成功返回 T 结果；不支持的操作符返回 InvalidOperator；除零返回
 *         DivisionByZero；溢出返回 Overflow。
 *
 * @par 运算规则
 * - 有符号 + - * 调用 arithmetic.hpp 的检查版本；无符号 + - * 按模 2^N
 *   回绕（C 无符号语义）。
 * - / 和 % 统一调用 div/mod（除零检查，有符号检查 INT_MIN/-1；无符号不回绕）。
 * - 关系/相等/逻辑运算返回 0 或 1（以 T 表示）。
 * @note T 由调用方按语义类型选定；本函数不做整数提升或通常算术转换。
 * @see sema::operand_type, eval_binary(TypeId,...)
 */
template<std::integral T>
CodeResult<T> eval_binary(
    TokenKind op,
    T lhs,
    T rhs
) noexcept;

/**
 * @brief 按具体 C++ 整数类型 T 计算一元运算。
 * @tparam T 已按表达式计算类型选定的整数类型（不含 bool）。
 * @param op 一元运算符的 TokenKind。
 * @param rhs 操作数，已转换为 T。
 * @return 成功返回 T 结果；不支持的操作符返回 InvalidOperator；有符号
 *         最小值取负返回 Overflow。
 *
 * @par 运算规则
 * Plus 返回原值；Minus 调用 neg（有符号 min 溢出，无符号回绕）；Bang 返回
 * rhs==0 的 0/1；Tilde 返回 T 位宽内的按位取反。T 由调用方选定，不做提升。
 * @see sema::operand_type, eval_unary(TypeId,...)
 */
template<std::integral T>
CodeResult<T> eval_unary(
    TokenKind op,
    T rhs
) noexcept;

/**
 * @brief 按 TypeId 分派宽度/符号性后计算二元运算。
 * @param type 操作数/计算类型，决定 T 是 int32_t/uint32_t/int64_t/uint64_t。
 * @param op 二元运算符。
 * @param lhs 左操作数位模式。
 * @param rhs 右操作数位模式。
 * @return 成功返回 IntegerValue 位模式；type 不是当前支持的 32/64 位整数时
 *         返回 InvalidExpression。
 *
 * 实现把 lhs/rhs 静态转换为所选 T（32 位类型会截断高位），调用模板版本后
 * 再转回 IntegerValue。当前只支持 32/64 位整数；8/16 位窄类型应先由调用方
 * 做整数提升（operand_type 已保证）。负数结果会按 T 做符号扩展后存入 64 位
 * IntegerValue（例如 int32 -1 变成 0xffffffffffffffff），调用方需按同一
 * TypeId 解释。
 * @see dispatch_integer (src/eval/evaluator.cpp)
 */
CodeResult<IntegerValue> eval_binary(
    TypeId type,
    TokenKind op,
    IntegerValue lhs,
    IntegerValue rhs
) noexcept;

/**
 * @brief 按 TypeId 分派宽度/符号性后计算一元运算。
 * @param type 操作数/计算类型。
 * @param op 一元运算符。
 * @param rhs 操作数位模式。
 * @return 成功返回 IntegerValue；type 不是当前支持的 32/64 位整数时返回
 *         InvalidExpression。
 *
 * 特例：Bang（`!`）不依赖 type 的宽度/符号性，直接返回 rhs==0 的 0/1；
 * 其余运算按 TypeId 选择 T 并截断输入。结果的符号扩展约定同二元重载。
 * @see dispatch_integer (src/eval/evaluator.cpp)
 */
CodeResult<IntegerValue> eval_unary(
    TypeId type,
    TokenKind op,
    IntegerValue rhs
) noexcept;
} // namespace eval
