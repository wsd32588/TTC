/**
 * @file eval_context.hpp
 * @brief 常量求值的工作栈、值栈、执行阶段/模式与可达性状态。
 *
 * EvalContext 是调用方可复用的求值工作区：work 保存尚未归约的表达式帧，
 * values 保存整数操作数栈；stage/mode 描述本次求值的阶段和严格程度。
 * Evaluator 的显式栈实现（stack_eval/fold_expr）和 IRBuilder 的低级表达式
 * 降级（LowerFrame）共用 EvalStep/EvalReach 的 Enter/AfterLhs/AfterRhs
 * 状态约定。
 *
 * 显式栈把递归的“进入节点—处理左子树—处理右子树—归约”拆成帧状态转换，
 * 避免深层表达式耗尽宿主调用栈；EvalReach 区分节点是必定执行、条件执行
 * 还是短路后不执行，用来决定是否跳过右子树、以及是否允许在非必然执行的
 * 路径上忽略溢出/除零（Opportunistic）。
 *
 * @par 数据所有权
 * EvalContext 拥有 work/values 两个 std::pmr::vector，内存来自构造时传入的
 * memory_resource；resource 必须比 EvalContext 活得久。EvalFrame 和
 * IntegerValue 都按值存入向量。EvalContext 不拥有 ExprTable，也不保存
 * 表达式指针；帧只存 ExprId，因此表达式表扩容不会使栈帧失效。
 *
 * @par 与其他模块的关系
 * - eval/evaluator.hpp：stack_eval/fold_expr 接收 EvalContext& 并使用
 *   work/values/mode（当前求值器读取 mode，不读取 stage）；eval_expr 不使用
 *   上下文。
 * - ir/ir_builder.cpp：IRBuilder 借用 EvalStep/EvalReach 实现自己的显式栈
 *   LowerFrame；其 reach 来自当前控制流/短路路径。
 * - lib/integer_value.hpp：values 的元素类型 IntegerValue。
 *
 * @par 设计约束
 * - 一次只能用于一次求值（非递归重入、非线程安全）；调用方可以跨表达式
 *   复用，但应在每次求值返回后确认 work/values 已清空。stack_eval 和
 *   fold_expr 的慢路径返回前都清空两栈；fold_expr 的连续后序快速路径不
 *   访问它们。
 * - EvalContext 只在 work/values 中保存 ExprId 与 IntegerValue，不保存
 *   节点指针；节点地址可能随 ExprTable 扩容失效，但编号稳定。
 * - EvalFrame 当前为 8 字节（ExprId + reach + step 及填充），
 *   test/expr_table.cpp 有 static_assert；调整字段会改变布局。
 * - stage 只保存阶段标签，当前求值器不读取；mode 是调用方对本次求值的
 *   策略输入，求值器不会自行修改。
 */
#pragma once

#include "ast/id.hpp"
#include "lib/integer_value.hpp"

#include <cstdint>
#include <memory_resource>
#include <vector>

namespace eval {

/// 显式求值栈中一帧的处理阶段。
///
/// 成功求值按 Enter -> (AfterLhs) -> AfterRhs 转换：
/// - Enter：刚进入节点，尚未访问子节点。叶子（Integer/DeclRef/Call）在本步
///   直接结束并交给归约回调；Unary 转到 AfterRhs 并压入操作数帧；Binary
///   转到 AfterLhs 并先压入左子树帧。
/// - AfterLhs：只用于 Binary；左子树已求值并留下结果。回调决定右子树的
///   EvalReach：若为 Never，直接弹出本帧（不压右子树、不调用完成回调）；
///   否则转到 AfterRhs 并压入右子树帧。
/// - AfterRhs：右子树（或 Unary 的操作数）已求值；下一步归约本节点。
///
/// 帧按后序处理：子节点帧总在父节点帧之上；子节点结束并弹出后父帧继续。
enum class EvalStep : std::uint8_t {
    Enter,    ///< 首次进入节点，尚未处理子节点。
    AfterLhs, ///< Binary 的左子树已求值，待决定右子树可达性。
    AfterRhs, ///< 右子树/一元操作数已求值，待归约本节点。
};

/// 求值所在的编译阶段标签。
///
/// 只作上下文标记，供调用方区分同一求值原语的用途；当前求值器不读取它，
/// 也不因 stage 改变行为。
enum class EvalStage : std::uint8_t {
    Preprocessor,   ///< 预处理器阶段。
    Semantic,       ///< 语义阶段；EvalContext 的默认值。
    Optimization,   ///< 优化/常量折叠阶段。
};

/// 常量求值的严格程度。
/// - Required：必须求出值；Overflow/DivisionByZero 等失败作为错误返回。
/// - Opportunistic：能求就求；遇到 Overflow/DivisionByZero 时保留原节点
///   并继续，其他错误仍传播。
///
/// fold_expr 使用 ctx.mode，并在 Conditional 可达的子树上改用
/// Opportunistic；IRBuilder 另有自身的 fold_mode 控制。
enum class EvalMode : std::uint8_t {
    Required,       ///< 必须求出值；算术失败作为错误传播。
    Opportunistic,  ///< 选择性求值；仅对 Overflow/DivisionByZero 回退为保留运算。
};

/// 一个表达式节点相对于当前值入口的执行可达性。
///
/// - Always：进入当前值入口时一定会求值到该节点。
/// - Conditional：取决于运行期左操作数/控制流，可能执行。
/// - Never：当前路径不可能执行（短路已决定结果），应跳过该子树。
///
/// 在显式求值循环中 reach 随帧传播：父帧的 reach 原样传给必然求值的
/// 子节点；短路时 AfterLhs 回调返回 Never，使右子树不压栈、本帧不调用
/// 完成回调（短路结果必须由回调自行写入/改写）。fold_expr 对 Conditional
/// 子树按 Opportunistic 处理，Required 只用于 Always 子树；IRBuilder 还
/// 会把 reach 与 fold_mode 组合成是否必须求值的判断。
enum class EvalReach : std::uint8_t {
    Always,         ///< 相对当前值入口一定执行。
    Conditional,    ///< 可能执行；求值失败通常按可选/保留处理。
    Never,          ///< 不可能执行；求值器跳过右子树与父节点归约。
};

/// 显式求值栈中的一帧：待处理节点、本节点的可达性和当前处理阶段。
/// 只保存 ExprId，不保存 Expr 指针；ExprTable 扩容后仍有效。
struct EvalFrame {
    ExprId node;                         ///< 待求值/待归约的表达式编号。
    EvalReach reach = EvalReach::Always; ///< 本节点相对当前值入口是否一定执行。
    EvalStep step = EvalStep::Enter;     ///< 当前处理阶段；新帧从 Enter 开始。
};

/// 可复用的求值工作区：显式工作栈、整数操作数栈和本次求值策略。
///
/// 调用方可以跨表达式复用两个栈，同一时间只用于一次求值。
/// 构造时预留 64 个元素的容量以减少扩容；clear() 只清空大小、保留容量。
/// work 和 values 都使用构造时传入的 pmr 资源。
///
/// @invariant 求值循环只处理 work.back()；进入时应保证两栈为空（调用方在
///             上一次求值返回后复用）。
/// @invariant stack_eval 在求值过程中用 values 保存后序结果，返回前清空；
///             fold_expr 只使用 work，慢路径返回前调用 clear() 一并清空两栈。
/// @invariant stage/mode 由调用方设置，求值器只读取 mode，不修改两者。
struct EvalContext {
    /// 构造工作区；resource 必须比对象活得久（默认使用 pmr 默认资源）。
    explicit EvalContext(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : work(resource), values(resource) {
        work.reserve(64);
        values.reserve(64);
    }

    /// 清空两个栈，保留容量；不重置 stage/mode。
    void clear() noexcept {
        work.clear();
        values.clear();
    }
    std::pmr::vector<EvalFrame> work;      ///< 显式求值栈；根帧在底部、当前帧在顶部。
    std::pmr::vector<IntegerValue> values; ///< stack_eval 的整数操作数栈；fold_expr 只使用 work。
    EvalStage stage = EvalStage::Semantic; ///< 本次求值的阶段标签；当前求值器不读取。
    EvalMode mode = EvalMode::Required;    ///< 本次求值的严格程度；fold_expr 读取。
};

} // namespace eval
