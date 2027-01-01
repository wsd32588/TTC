/**
 * @file ir_builder.hpp
 * @brief IRBuilder：把 TranslationUnit 中的函数降级为 IRFunction/IRModule。
 *
 * @par 数据所有权
 * IRBuilder 只借用 const TranslationUnit&（构造时传入，必须比 builder 及其降级
 * 过程活得久）；不拥有 AST、源码文本、类型表或符号表。builder 自己持有降级
 * 用的临时状态：loops_、values、slots_。lower_module 成功后返回的 IRModule
 * 按值持有函数，不引用 builder；函数名由 IRFunction 复制保存，但 IR 中保存的
 * TypeId 仍需由产生它的类型定义解释。
 *
 * @par 与其他模块的关系
 * IRBuilder 读取 TranslationUnit 的函数/表达式/语句/变量表，使用
 * lower_integer_type 选择 IRIntType，用 IRFunction 建立槽、标签和指令；失败
 * 通过 CodeResult 传播，模块不会包含半成品。CLI 的 --dump-ir/-S 与测试直接
 * 使用它；verify 和 dump 是独立步骤，lower_module 不调用它们。
 *
 * @par 设计约束
 * - 每次 lower_function 只处理一个函数：先构造局部 IRFunction，完成后才移入
 *   IRModule；任何一步失败都丢弃该函数，不交付部分模块。
 * - builder 不是线程安全的，也不支持重入；lower_expr/lower_stmt 可被测试
 *   逐个调用，但它们共享 values/slots_/loops_ 临时栈。
 * - slots_ 以 VarDeclId 的下标映射到 SlotId，构造时按 unit.variables.size()
 *   分配；slots_ 不拥有变量，变量生命周期由 AST 决定。
 * - 常量折叠由构造参数 fold_mode 控制；为 nullopt 时保留算术指令，但语义上
 *   必须的控制流和短路仍会生成。
 */
#pragma once

#include "ir/ir_module.hpp"
#include "units/translation.hpp"
#include "lib/result.hpp"
#include "eval/eval_context.hpp"
#include <optional>

#include <vector>

/// 降级跳转表达式后的静态结果：是否一定、从不或可能转入目标标签。
///
/// Always 表示所有路径都转入目标（通常条件已折叠为常量）；Never 表示当前
/// 路径不会转入目标；Maybe 表示运行期条件决定。它描述控制流结果，不是布尔
/// 表达式值，也不表示整个函数是否一定终止。
enum class JumpState:uint8_t { Always, Never, Maybe };

/// 一层循环的跳转目标与 break/continue 使用记录。
///
/// break_target 是循环出口标签，continue_target 是下一轮入口/步进标签。
/// has_break/has_continue 记录循环体内是否出现过相应跳转；即使循环体以
/// return 结束，只要出现过 continue/break，仍可能需要生成目标标签，因为
/// 跳转所在路径不一定能顺序到达循环体末尾。
struct LoopContext {
    LabelId break_target; ///< break 应跳转的出口标签。
    LabelId continue_target; ///< continue 应跳转到的下一轮标签。
    bool has_break{}; ///< 循环体内出现过 break；用于保留出口/结束路径。
    bool has_continue{}; ///< 循环体内出现过 continue；用于保留条件/步进标签。
};

/// 把 TranslationUnit 中的函数降级为 IRFunction/IRModule 的构建器。
///
/// 构造时借用 TranslationUnit；每次 lower_function 构建一个独立 IRFunction，
/// lower_module 按 top_level 顺序组装模块。失败以 CodeResult 返回，已生成的
/// 指令只存在于被丢弃的局部函数中。
///
/// @warning 调用方必须让 unit 在整个降级期间存活；builder 的临时栈不可跨线程
///          共享或重入。
class IRBuilder {
public:
    /// 以 unit 构造构建器；fold_mode 为空表示不尝试算术/一元常量折叠并保留
    /// 对应指令，有值时启用折叠：Required 对必然执行路径上的溢出/除零报错，
    /// Opportunistic 保留这些运算。slots_ 按 unit.variables.size() 初始化。
    explicit IRBuilder(
        const TranslationUnit& unit,
        std::optional<eval::EvalMode> fold_mode = std::nullopt
    )
        : unit_(unit), fold_mode_(fold_mode), slots_(unit.variables.size()){}

    /**
     * @brief 降级翻译单元中的全部顶层函数，全部成功后才返回模块。
     * @return 成功时返回按源码顺序包含全部函数的 IRModule；任一函数失败则
     *         返回该错误，调用方得不到部分模块。
     * @pre unit_ 在构造后仍然有效；builder 的临时栈没有被其他调用交错使用。
     * @post 成功时不修改 TranslationUnit；每个 IRFunction 的指令、槽、标签和
     *       常量池均按函数独立生成。函数名由 IRFunction 复制保存，不借用源码。
     * @warning 不调用 verify；需要检查时由调用方另行调用。函数逐个构建，后一个
     *          函数失败会丢弃此前已构建的函数。
     * @par Complexity
     * 与生成的指令总数及 AST 遍历量成线性关系。
     * @see IRBuilder::lower_function, verify
     */
    CodeResult<IRModule> lower_module();

private:
    const TranslationUnit& unit_; ///< 借用的 AST 容器；必须比 builder 活得久。
    std::optional<eval::EvalMode> fold_mode_; ///< 空表示不折叠算术常量；有值表示启用折叠策略。
    std::vector<LoopContext> loops_; ///< 当前嵌套循环栈；break/continue 取栈顶目标。
    std::vector<Operand> values; ///< lower_expr 的操作数工作栈；每次 lower_expr 开始时清空。
    std::vector<SlotId> slots_; ///< VarDeclId 下标到 SlotId 的映射；未降级声明的条目无效。
    /// 降级一条语句。成功值 true 表示该语句保证不顺序落入后续语句（所有路径
    /// 都不再顺序执行后续语句），false 表示可能继续执行下一条语句；错误与
    /// bool 状态是独立维度，lower_function 用该 bool 决定是否补隐式返回。
    CodeResult<bool> lower_stmt(StmtId id, IRFunction& target);

    CodeResult<void> lower_expr_stack(
        ExprId id,
        IRFunction& target,
        eval::EvalReach reach = eval::EvalReach::Always
    );
    /**
     * @brief 降级一个表达式，产生立即数或指令结果操作数。
     * @param id 表达式在 TranslationUnit 中的编号。
     * @param target 正在构建的函数；可能向它追加 LoadSlot/运算指令。
     * @param reach 当前表达式相对入口的可达性；条件/短路子树上较宽松的 reach
     *              使溢出/除零折叠失败在非 Required 模式下保留为运行时指令。
     * @return 成功时为 Immediate 或 Result（不会返回 Slot/Constant）；AST、类型
     *         或指令构造失败时返回错误（由调用方用 TRY 传播），不会以
     *         Ok(Invalid) 表示失败。
     * @pre id 属于 unit_；target 是本次 lower_function 的局部函数。
     * @post 调用开始时清空内部 values 栈；成功时栈上留下一个操作数并转换为
     *       返回值，下一次调用会再次清空。
     * @par Algorithm
     * 用显式工作栈做后序遍历（Enter/AfterLhs/AfterRhs），避免深层表达式耗尽
     * 宿主调用栈；短路逻辑会生成中间标签、BrZero 和结果槽；最后用 as_value
     * 把 Slot 转换为 LoadSlot 结果。
     * @warning 当前不支持 Call 和部分类型/运算符，会返回错误；不保证所有 AST
     *          节点都能降级。
     * @see as_value, lower_stmt
     */
    CodeResult<Operand> lower_expr(
        ExprId id,
        IRFunction& target,
        eval::EvalReach reach = eval::EvalReach::Always
    );
    /// 构造一个 IRFunction：写入签名、映射形参与局部变量槽、降级函数体并在
    /// 需要时补隐式返回。失败返回错误；成功返回的函数不自动经过 verify。
    /// @pre fn 是 unit_ 中已解析的函数声明，形参和函数体编号有效。
    /// @post main 自然结束补 ret 0，其他函数自然结束补 ret_void；C++ 非 main
    ///       函数名使用修饰名。
    [[nodiscard]] CodeResult<IRFunction> lower_function(const FunctionDecl& fn);
    /// 把词法运算符映射为 IR 操作码；当前不支持时返回 IROpcode::InValid。
    IROpcode lower_unary_op(TokenKind op);
    /// 把词法二元运算符映射为 IR 操作码；当前不支持时返回 IROpcode::InValid。
    IROpcode lower_binary_op(TokenKind op);
    /**
     * @brief 确保操作数作为值使用：Immediate/Result 原样返回，Slot 生成 LoadSlot。
     * @return 可参与运算的操作数；Slot 被替换为新的 LoadSlot 结果，失败返回错误。
     * @pre operand 是当前表达式栈上的有效操作数；Slot 必须在 target 槽表范围内。
     * @post 可能向 target 追加一条 LoadSlot；不修改 operand。
     * @warning 对 Invalid/Constant、无效槽或非整数槽返回错误。
     */
    [[nodiscard]]
    CodeResult<Operand> as_value(
        Operand operand,
        IRFunction& target
    );
    /**
     * @brief 把条件表达式降级为朝 destination 的跳转序列，并返回静态跳转状态。
     * @param jump_on_true true 表示条件为真时跳转，false 表示条件为假时跳转。
     * @param destination 目标标签；必须已由 target.new_label 分配。
     * @param reach 条件表达式相对入口的可达性。
     * @return Always/Never/Maybe 表示一定、从不或可能转入目标；常量条件可被
     *         折叠成不生成跳转，或生成以 0/1 为条件的 BrZero。
     * @post 可能追加条件求值、LogicNot、BrZero 和中间标签；短路 && / || 会生成
     *       中间标签和落入路径。
     * @warning 目标标签的 Label 指令不在本函数中生成，由调用方在合适位置追加。
     */
    CodeResult<JumpState> lower_jump(
        ExprId id,
        bool jump_on_true,
        LabelId destination,
        IRFunction& target,
        eval::EvalReach reach = eval::EvalReach::Always
    );

    CodeResult<std::string> function_link_name(
        const FunctionDecl& fn
    ) const;
};
