/**
 * @file ir_builder.cpp
 * @brief IRBuilder 实现：把 TranslationUnit 中的函数定义降低为整数 IR。
 *
 * IRBuilder 每次 lower_function 处理一条函数定义：lower_stmt 遍历函数体，
 * lower_expr 用显式后序栈把表达式降低成指令和值操作数，lower_jump 把条件
 * 变成跳转。局部变量与逻辑短路临时量统一放入 IRFunction 的槽表；分支和循环
 * 使用函数内唯一的 LabelId，标签位置由指令流中的 Label 指令决定。
 *
 * @par 数据所有权
 * IRBuilder 只借用 TranslationUnit（unit_ 是 const 引用），不拥有 AST、类型表
 * 或源码文本；AST 节点、VarDeclId 和 TypeId 在 builder 构造及 lower_* 调用期间
 * 必须有效，且 unit 必须在构造 builder 前完成解析。lower_function/lower_module
 * 产生的 IRFunction 拥有指令、常量、槽类型和复制后的函数名；它不保存 AST
 * 指针或 VarDeclId，只保存 TypeId 等值编号（若编号指向动态类型，解释时仍需对应
 * TypeTable）。slots_ 是按 VarDeclId.index 索引的
 * 平铺映射（不是作用域栈），values 是 lower_expr 每次调用清空的工作栈，
 * loops_ 是当前循环上下文的栈；它们都只属于本次构建，不随 IRFunction 交付。
 *
 * @par 与其他模块的关系
 * 输入是 Parser 写入 TranslationUnit 的函数声明与语句/表达式/变量表，以及
 * Eval 的求值规则（EvalMode/EvalReach、eval_unary/eval_binary）。本文件不修改
 * AST，也不递归下降解析；C++ 函数名通过 abi/mangle 生成链接名。产物由 dump_ir
 * 打印、由 ir/verify 独立检查、由 x86-64 后端消费；lower_module 本身不调用
 * verify，Builder 按构造规则生成 IR，而不是靠 verifier 发现的错误来保证合法性。
 *
 * @par 设计约束
 * - 当前只支持整数、局部变量槽、if/while/do/for、break/continue，且不支持调用
 *   表达式；ExprKind::Call 直接返回 not_supported。
 * - 指令以后序追加：子表达式先产生指令，父运算后追加；Result 只引用更早的
 *   指令。形参槽固定为 0..n-1，局部槽与短路临时槽从 n 开始增长。
 * - 值操作数只能是 Immediate 或 Result；裸 Slot 只能放在 LoadSlot 的输入或
 *   StoreSlot 的目的位置，由 as_value 延迟物化。
 * - 控制流使用 Label/Jmp/BrZero/Ret；成功降低整个函数时，所有被引用的标签都会
 *   定义，且除最后一条外，终止指令后紧跟 Label（与 verify 和后端约定一致）。
 * - 失败立即通过 CodeResult 返回，已追加的指令不回滚；lower_module 仅在所有
 *   函数成功后交付模块，失败时部分 IR 留在局部对象中被销毁。
 */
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


/**
 * @brief 查询一元运算符对应的 IR 操作码。
 * @param op 源语言一元运算符。
 * @return def/ir_unary.def 中的 IROpcode；没有对应 lowering 时返回
 *   IROpcode::InValid。
 * @note 只做静态映射，不检查操作数类型。一元 + 在 lower_expr 中按恒等处理，
 *   不会进入本函数；其余支持的一元运算符由 def/ir_unary.def 决定（含
 *   Bang → LogicNot），未登记时返回 InValid。
 */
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

/**
 * @brief 查询普通二元运算符对应的 IR 操作码。
 * @param op 源语言二元运算符。
 * @return def/ir_binary.def 中的 IROpcode；没有对应 lowering 时返回
 *   IROpcode::InValid。
 * @note 只覆盖算术和比较：赋值在 lower_expr 中单独生成 StoreSlot，&&/|| 走
 *   短路路径，都不经过本函数。
 */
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

CodeResult<std::string> IRBuilder::function_link_name(
    const FunctionDecl& fn
) const {
    const bool is_main =
        fn.name == "main" &&
        fn.namespace_id == unit_.namespaces.global();

    if (unit_.language == Language::C || is_main) {
        return CodeResult<std::string>::Ok(std::string(fn.name));
    }

    std::vector<TypeId> param_types;
    for (const VarDeclId id : unit_.functions.params(fn)) {
        const auto* param = unit_.variables.get(id);
        if (!param) {
            return std::make_error_code(std::errc::invalid_argument);
        }
        param_types.push_back(param->type);
    }

    return mangle_function(fn, unit_.namespaces, unit_.types, param_types);
}
/**
 * @brief 把操作数变成可直接作为指令值输入的形式：Slot 按需加载为 LoadSlot 结果。
 * @param operand 待消费的操作数，可能来自 DeclRef 留下的槽位置。
 * @param target 当前 IRFunction，用于查询槽类型并追加 LoadSlot。
 * @return Immediate/Result 原样返回；Slot 返回新 LoadSlot 指令的结果；
 *   其他种类（如 Invalid/Label）返回 invalid_argument。
 * @pre operand.kind==Slot 时槽必须在 target 的槽表中且类型可降低为整数类型。
 * @post 只在 Slot 情况下追加指令；不修改 operand，也不把 Slot 留在值位置。
 * @par Algorithm
 * DeclRef 在遍历阶段只压入槽位置，避免每个变量引用立即读槽；算术、比较、逻辑
 * 等需要值时才在这里插入 LoadSlot，int_type 由槽类型经 lower_integer_type 决定。
 * 赋值左值与这里分离：赋值把裸 Slot 作为 StoreSlot 的目的，不经过 as_value。
 * @warning 追加失败映射为 operation_canceled；槽类型非法时 lower_integer_type
 *   先返回 EvalError::InvalidExpression。槽编号越界时 slot_type 返回无效 TypeId，
 *   同样走该错误路径，而不是由本函数检查编号范围。
 */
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

// 以下辅助结构/函数只在 ir_builder.cpp 内使用，用 target/frame 作为显式参数，
// 不暴露到 IRBuilder 的接口。
namespace {
/**
 * @brief lower_expr 显式后序栈的一帧。
 * @invariant Enter 时尚未取子结果；AfterLhs 时左子结果已在 values 栈顶；
 *   AfterRhs 时所需子结果已就绪（一元一个、二元两个）。end_label 和
 *   result_slot 只在 &&/|| 已发出运行时短路分支后有效。
 */
struct LowerFrame {
    ExprId node;
    eval::EvalReach reach;
    eval::EvalStep step = eval::EvalStep::Enter;
    LabelId end_label{};
    SlotId result_slot{};

    std::uint32_t next_arg{};
};

// 只有 && 和 || 需要短路和运行时汇合；其余二元运算走普通后序求值。
constexpr bool is_logical_binary(const Expr& node) noexcept {
    return node.kind == ExprKind::Binary &&
           (node.op == TokenKind::LogicalAnd || node.op == TokenKind::LogicalOr);
}

/**
 * @brief 把立即数规范化为目标 IR 整数类型在栈上的 64 位表示。
 * @param value 源位模式。
 * @param type 目标整数宽度与符号性。
 * @return I32 符号扩展到 64 位，U32 零扩展，I64/U64 原样返回。
 * @note 与 eval_binary/eval_unary 和后端对栈上规范值的约定一致：窄类型必须
 *   按符号性补齐高 32 位，赋值表达式才能直接复用截断后的立即数作为结果。
 */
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

/**
 * @brief 把整数操作数归一化为逻辑值 0/1 的 Operand。
 * @param value 已求值的操作数，必须是 Immediate 或 Result（调用方先 as_value）。
 * @param expr_type 源表达式类型，用于整数提升后选择比较宽度。
 * @param target 当前目标函数，必要时追加 CmpNe 指令。
 * @return 输入为立即数时返回 Immediate(0/1)；否则返回 CmpNe 指令结果。
 * @pre value 不含 Slot；expr_type 能提升为整数类型。
 * @post 立即数不追加指令；非立即数追加一条与 0 比较的 CmpNe，结果值域为 0/1。
 * @warning CmpNe 的 int_type 是操作数提升后的类型，不是 C 逻辑结果通常的 int；
 *   当前只用它提供的 0/1 值，后续使用处再按自己的类型处理。
 */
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

/**
 * @brief 为运行时短路的 &&/|| 发出默认结果槽、初值和跳过右操作数的分支。
 * @param op LogicalAnd 或 LogicalOr（由调用方保证）。
 * @param lhs 已求值且不是 Immediate 的左操作数。
 * @param target 当前目标函数。
 * @param frame 所属 lower_expr 栈帧；成功时填入 end_label 和 result_slot。
 * @return 成功 Ok()；标签/槽分配失败返回 result_out_of_range，追加指令失败返回
 *   operation_canceled。
 * @pre op 是逻辑运算符且 lhs 不是立即数；立即数短路由 lower_expr 静态处理。
 * @post 追加默认 StoreSlot、|| 需要的 LogicNot、BrZero；左值已定局时直接跳
 *   稍后由 finish_logic_shortcut 定义的 end_label，否则落入右操作数路径。
 * @par Algorithm
 * && 的定局值是 lhs==0，槽初值为 0，lhs 为零时跳 end 跳过 rhs。|| 的定局值是
 * lhs!=0，槽初值为 1，先对 lhs 取 LogicNot 再 BrZero，使 lhs 非零时跳 end。
 * 两条路径最后在 end_label 汇合，由 LoadSlot 统一读出结果。结果槽类型为 int，
 * StoreSlot/LoadSlot 的 int_type 固定为 I32。
 * @warning 中途失败可能已经在 target 中留下部分指令；frame 仅在全部成功后更新，
 *   调用方应把失败视为整次表达式降低失败。
 */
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

/**
 * @brief 完成运行时短路：写入 rhs 的 0/1 值、定义汇合标签并读回结果槽。
 * @param rhs_bool 右操作数归一化后的 0/1 操作数。
 * @param done 已由 begin_logic_shortcut 填好 end_label/result_slot 的栈帧副本。
 * @param target 当前目标函数。
 * @return 成功时返回 LoadSlot 指令的结果操作数；追加指令失败返回
 *   operation_canceled。
 * @pre done.end_label 和 done.result_slot 有效；rhs_bool 不含 Slot。
 * @post 依次追加 StoreSlot、Label、LoadSlot：从右操作数落入的路径写槽，左值
 *   短路跳来的路径读默认值，最后都从 LoadSlot 得到 0/1。
 * @warning 追加失败时不补发标签，错误路径的局部 IR 可能不完整。
 */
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
    TRY_VOID(lower_expr_stack(id, target, reach));

    if (values.size() != 1) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    return as_value(values.back(), target);
}

/**
 * @brief 以后序方式把表达式 AST 降低为 IR，返回入口处可用的单个值操作数。
 * @param id 表达式根编号，必须在 unit_.expressions 中。
 * @param target 当前目标函数；指令直接追加到这里。
 * @param reach 表达式相对当前入口是否必然执行；只影响 Required 模式下常量
 *   折叠的严格程度，不改变生成的求值路径。
 * @return 成功时返回 Immediate 或 Result 操作数（根为 DeclRef 时会在末尾追加
 *   LoadSlot）；失败返回错误：节点缺失/种类不支持为 invalid_argument，调用为
 *   not_supported，Required+Always 下的算术诊断保留求值器错误（EvalError），
 *   指令追加失败为 operation_canceled，无 lowering 的运算符为 unsupported(op)。
 * @pre 从 id 可达的 AST 节点有效，type_of 已由前端填写；槽映射集合完整
 *   （slots_ 在构造 builder 时按 variables 表确定）。本函数不可重入：它共享
 *   成员 values 作为求值栈。
 * @post 成功时按后序向 target 追加指令，最终结果可直接用于父节点；values 在
 *   成功返回时留下恰好一个元素（返回值本身）。失败时可能已追加子表达式的
 *   指令或改动了 values，不回滚；下一次进入会先清空 values。
 * @par Algorithm
 * 局部 works 栈模拟递归后序，帧记录 node、reach、step 和短路汇合信息。Enter
 * 时叶子直接产生操作数（Integer 压入 Immediate，DeclRef 压入延迟的 Slot）；
 * Unary 压入 rhs，Binary 先压入 lhs 并进入 AfterLhs。AfterLhs 对普通二元运算
 * 再压入 rhs；对 &&/|| 先物化 lhs，若 lhs 为立即数且已短路，则压入 0/1 并
 * 丢弃整个右子树，否则为运行时短路建立结果槽、默认值、分支（
 * begin_logic_shortcut），再以 Conditional reach 压入 rhs。AfterRhs 弹出帧并
 * 组合子结果：逻辑运算把 rhs 归一化为 0/1，有短路标签时经 finish_logic_shortcut
 * 写槽、发标签、LoadSlot 读回；一元/二元运算先 as_value 物化操作数，再尝试
 * 常量折叠，不能折叠时追加运算指令。最终 values 深度必须为 1，再经 as_value
 * 返回。栈帧保存下来的是值，因此 DeclRef 的槽读取推迟到被消费时。
 * @par 赋值与类型
 * 二元赋值是唯一接受裸 Slot 左值的运算：左值必须是 DeclRef 压入的 Slot，右值
 * 先物化，然后追加 StoreSlot（int_type 取目标槽类型）。赋值表达式的结果取转换
 * 到槽类型后的值：立即数用 truncate_immediate 截断/扩展；非立即数且 rhs 的 AST
 * 类型与槽类型不同则重新 LoadSlot 得到截断值，类型相同则直接复用 rhs。左值不是
 * Slot（如 +x、a+b）时返回 invalid_argument。
 * @par 折叠与 reach
 * fold_mode_ 为空时不折叠算术；Required/Opportunistic 且操作数全为 Immediate
 * 时调用 eval_unary/eval_binary，成功就以 Immediate 替换结果。失败时只有
 * reach==Always 且 fold_mode_==Required 的 Overflow/DivisionByZero 会立即报错；
 * Conditional（短路右路径）或 Opportunistic 下这两个异常回退为生成指令，其他
 * 异常（如 InvalidOperator）始终报错。逻辑立即数短路和 jump 状态判定不受
 * fold_mode_ 影响；fold_mode_ 只控制算术常量折叠。
 * @warning 折叠先于 lower_unary_op/lower_binary_op 执行，立即数上的非法运算符
 *   可能先得到求值器错误而非 unsupported。编译期已短路的右子树完全不被遍历，
 *   其中的 unsupported 节点也不会被诊断。失败后 target 中的部分指令不撤销，
 *   调用方应把一次 lower_expr 失败视为整次 lowering 失败。
 * @see as_value, begin_logic_shortcut, finish_logic_shortcut, lower_jump
 */
CodeResult<void> IRBuilder::lower_expr_stack(
    ExprId id,
    IRFunction& target,
    eval::EvalReach reach
) {
    // values 是复用的后序求值栈；入口清空以隔离上一次调用或失败留下的元素。
    values.clear();
    // 显式 works 栈代替宿主递归，父帧保存 reach/step 及短路汇合信息。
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
                // 只压入槽位置；真正读槽推迟到 as_value，赋值左值因此保留裸 Slot。
                values.push_back(slot_of(slots_[node->declaration.index]));
                works.pop_back();
                continue;
            case ExprKind::Call:{
                const auto* fn = unit_.functions.get(node->call.callee);
                if (!fn) {
                    return make_error_code(std::errc::invalid_argument);
                }
                const auto args = unit_.expressions.arguments(frame.node);
                if (frame.next_arg != 0) {
                    values.back() = TRY(as_value(values.back(), target));
                }
                
                if (frame.next_arg < args.size()) {
                    const ExprId child = args[frame.next_arg++];
                    const auto child_reach = frame.reach;
                    
                    works.push_back({
                        .node = child,
                        .reach = child_reach
                    });

                    continue;
                }

                const auto arguments = std::span<const Operand>(values).last(args.size());
                const std::string callee_name = TRY(function_link_name(*fn));
                const auto callee = target.add_call(callee_name, arguments);

                if (!callee.valid()) {
                    return std::make_error_code(std::errc::result_out_of_range);
                }      
                /*
                const auto param = unit_.functions.params(*fn);
                const auto argument_ts = unit_.expressions.arguments(frame.node);
                */
                const bool  is_void_call = fn->return_type == ast::void_type;
                if (is_void_call && works.size() != 1) {
                    return make_error_code(std::errc::invalid_argument);
                }
                const InstId inst = is_void_call
                ? target.append(IROpcode::CallVoid, call_site_of(callee))
                : target.append(
                    IROpcode::Call,
                    call_site_of(callee),
                    {},
                    TRY(lower_integer_type(fn->return_type))
                );
                if (!inst.valid()) {
                    return std::make_error_code(std::errc::operation_canceled);
                }

                values.resize(values.size() - args.size(), Operand{});
                if (!is_void_call) {
                    values.push_back(result_of(inst));
                }
                works.pop_back();
                continue;
            }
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
                // 普通二元运算两侧都会求值：左结果留在 values，继续降低 rhs。
                frame.step = eval::EvalStep::AfterRhs;
                const auto child_reach = frame.reach;
                works.push_back(LowerFrame{.node = node->children.rhs, .reach = child_reach});
                continue;
            }

            if (values.empty()) return std::make_error_code(std::errc::invalid_argument);
            // &&/|| 的左操作数总是求值；DeclRef 在这里才 LoadSlot 物化成值。
            const Operand lhs = TRY(as_value(values.back(), target));
            values.pop_back();

            if (lhs.kind == OperandKind::Immediate &&
                should_short_circuit(node->op, lhs.imm)) {
                // 立即数左值在编译期即可判定短路：0 && ... 得 0，非 0 || ... 得 1。
                // 此时右子树整体不可达，不遍历也不发指令。
                values.push_back(immediate(lhs.imm != 0));
                works.pop_back();
                continue;
            }

            eval::EvalReach rhs_reach = frame.reach;
            if (lhs.kind != OperandKind::Immediate) {
                // 左值不是立即数：建立结果槽、默认值和跳过 rhs 的分支；rhs 只在
                // 左值未定局时执行，因此其 reach 降为 Conditional。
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

                // 逻辑结果统一为 0/1：先归一化 rhs，有运行时短路时再经槽汇合两路。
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
                // 目前只有整数；一元 + 是恒等运算，物化后保留栈顶值，不发指令。
                values.back() = TRY(as_value(values.back(), target));
                if (node->op == TokenKind::Plus) continue;
                // 立即数的一元运算尝试常量折叠；失败时按 reach/fold_mode_ 报错或回退。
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

                // rhs 先物化、lhs 后物化只影响 LoadSlot 的发射顺序；指令中的
                // lhs/rhs 位置仍与 AST 一致。
                rhs = TRY(as_value(rhs, target));
                if (node->op == TokenKind::Assign) {
                    // 赋值左值必须是 DeclRef 留下的裸 Slot；其他左值（如 +x）没有
                    // 可写位置，直接报 invalid_argument。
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
                    // 赋值表达式的值取转换到目标槽类型后的结果：立即数按槽类型
                    // 截断/扩展；非立即数且 rhs 类型与槽不同则重新 LoadSlot 得到
                    // 截断值，类型相同则直接复用 rhs。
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
                // 只有两个操作数都是立即数且启用折叠时才尝试求值；规则见 required。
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

    // 正常后序遍历结束时根表达式恰好留下一个值；多余或缺失说明栈纪律或 AST
    // 结构异常。根若是 DeclRef，最后的 as_value 会把 Slot 物化成 LoadSlot 结果。
    if (values.size() !=
        (unit_.expressions.type_of(id) == ast::void_type ? 0u : 1u)) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    return CodeResult<void>::Ok();
}

/**
 * @brief 合并 &&/|| 短路中左、右子表达式的跳转状态。
 * @param direct true 表示左值定局时直接跳 destination（lower_jump 的情况 A），
 *   false 表示左值定局时跳到 fallthrough 并跳过右操作数（情况 B）。
 * @param lhs 左子表达式返回的状态。
 * @param rhs 右子表达式返回的状态；左值为 Always 时右子树不可达，rhs 不能代表
 *   有效路径。
 * @return 沿当前入口所有路径汇总后的跳转状态。
 * @pre 输入是合法的 JumpState；本函数不发射指令、也不看 reach。
 * @par 规则
 * 左值 Always：情况 A 所有路径都跳 destination -> Always；情况 B 所有路径在
 * 定局时跳过右值且不跳 destination -> Never。左值 Never：所有路径都落到右值 ->
 * 返回 rhs。左值 Maybe：情况 A 只有 rhs==Always 才补满所有路径成为 Always；
 * 情况 B 中定局路径不跳，只有 rhs==Never 才能确定 Never；其余为 Maybe。
 */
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

/**
 * @brief 为表达式生成条件跳转：真值等于 jump_on_true 时跳到 destination。
 * @param id 条件表达式编号。
 * @param jump_on_true true 表示表达式为真时跳，false 表示为假时跳。
 * @param destination 目标标签，由调用方在稍后定义（分支/循环汇合点）。
 * @param target 当前目标函数。
 * @param reach 表达式是否必然执行；向下传播用于 Required 模式的折叠严格度。
 * @return 成功时返回 JumpState：Always 表示当前路径总是跳，Never 表示从不跳
 *   （控制落到下一条指令），Maybe 表示运行期根据值决定；失败沿 CodeResult 传播。
 * @pre destination 最终必须由调用方定义；表达式 AST 有效；本函数不可重入地
 *   使用 lower_expr 的 values 栈（两者串联调用，不嵌套）。
 * @post 值在编译期可判定时可能不追加指令（确定不跳）或追加以常量 0 为条件的
 *   BrZero（确定跳）；否则追加条件分支。无论哪种情况，调用方都可用返回状态
 *   判断后续代码是否可达。
 * @par Algorithm
 * - `!e` 翻转 jump_on_true 后递归，不生成指令。
 * - `&&`/`||` 按短路处理。定局值 sc 对 && 是 false、对 || 是 true：若
 *   jump_on_true==sc，左值定局时直接跳 destination（情况 A）；否则左值定局时
 *   应跳过 rhs 并落到下一条指令，因此为 lhs 建立 fallthrough 标签（情况 B）。
 *   左值不保证直接短路时，rhs 的 reach 降为 Conditional。
 * - 其他表达式先 lower_expr 得到值：立即数直接得到 Always/Never；非立即数在
 *   jump_on_true 时先取 LogicNot，再追加 BrZero（值为 0 时跳），返回 Maybe。
 * @par 状态与折叠
 * 常量条件能否被识别取决于 lower_expr 是否把算术折叠成 Immediate（fold_mode_）
 * 以及逻辑短路分析；fold_mode_ 为空时，非立即数条件通常返回 Maybe。逻辑运算
 * 的立即数定局和 JumpState 分析不受 fold_mode_ 控制。
 * @warning 情况 A 左值 Always 时直接返回，不遍历右子树；情况 B 左值 Always 时
 *   仍定义 fallthrough 标签后返回 Never。两条路径都可能跳过右侧表达式的诊断。
 *   逻辑嵌套使用宿主递归，深度等于表达式嵌套深度。
 * @see merge_jump, lower_expr, JumpState
 */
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
        // !e 的真假相反，只需翻转跳转方向，不生成指令。
        return lower_jump(
            node->children.rhs,
            !jump_on_true,
            destination,
            target,
            reach
        );
    }

    if (is_logical_binary(*node)) {
        // 离散数学的“吸收元”：撞上这个值，当前运算符就直接定局。
        // && 的定局值是 false，|| 的定局值是 true；sc 同时表示左值一命中就应跳的真值。
        const bool sc = (node->op == TokenKind::LogicalOr); // || 是 true，&& 是 false

        if (jump_on_true == sc) {
            // 情况 A：定局方向和调用方想跳的方向一致 -> 命中就直接跳 target。
            // 左值不命中时继续检查 rhs，整式真值就是 rhs 的真值。
            const auto lhs = TRY(lower_jump(
                node->children.lhs, sc, destination, target, reach
            ));
            if (lhs == JumpState::Always) {
                // 左值所有路径都已直接跳 destination，rhs 是死代码，不再遍历。
                return CodeResult<JumpState>::Ok(JumpState::Always);
            }

            // 左值可能已跳走时，rhs 只在左值未定局的路径执行；左值 Never 时与父级同 reach。
            const auto rhs_reach = lhs == JumpState::Never
                ? reach
                : eval::EvalReach::Conditional;
            const auto rhs = TRY(lower_jump(node->children.rhs, jump_on_true,destination, target, rhs_reach));
            return CodeResult<JumpState>::Ok(merge_jump(true, lhs, rhs));
        }

        // 情况 B：定局方向和调用方相反 -> 左值定局时跳过 rhs，直接落到下一条指令。
        // 为这条路径和 rhs 执行完的路径建立共同落点 fallthrough。
        const LabelId fallthrough = target.new_label();
        if (fallthrough.is_invalid()) {
            return make_error_code(std::errc::result_out_of_range);
        }
        const auto lhs = TRY(lower_jump(
            node->children.lhs, sc, fallthrough, target, reach
        ));
        if (lhs == JumpState::Always) {
            // 左值所有路径都命中定局值并跳 fallthrough：rhs 被跳过，且绝不跳
            // destination。仍需定义 fallthrough，保证前面的 Jmp 后有 Label。
            const InstId label = target.append(
                IROpcode::Label, label_of(fallthrough));
            if (!label.valid()) {
                return make_error_code(std::errc::operation_canceled);
            }
            return CodeResult<JumpState>::Ok(JumpState::Never); // rhs 跳过，且绝不跳 destination
        }

        // 左值 Maybe 时只有未定局路径会执行 rhs，因此 rhs 的 reach 降为 Conditional。
        const auto rhs_reach = lhs == JumpState::Never
            ? reach
            : eval::EvalReach::Conditional;
        const auto rhs = TRY(lower_jump(node->children.rhs,jump_on_true, destination, target, rhs_reach));
        // 左值短路跳来的路径与 rhs 执行完的路径在此汇合，继续执行后续指令。
        const InstId label = target.append(
            IROpcode::Label, label_of(fallthrough));
        if (!label.valid()) {
            return make_error_code(std::errc::operation_canceled);
        }
        return CodeResult<JumpState>::Ok(merge_jump(false, lhs, rhs));
    }

    // 其余表达式（变量、赋值、比较、算术等）先按普通表达式求出值。
    Operand condition = TRY(lower_expr(id, target, reach));
    JumpState state = JumpState::Maybe;
    if (condition.kind == OperandKind::Immediate) {
        const bool truth = condition.imm != 0;

        if (truth != jump_on_true) {
            // 常量条件确定不跳：不发分支，控制自然落到下一条指令。
            return CodeResult<JumpState>::Ok(JumpState::Never);
        }

        // 常量条件确定跳：用 BrZero(0) 表示无条件跳转，保持指令形状统一。
        state = JumpState::Always;
        condition = immediate(0);
    } else if (jump_on_true) {
        // BrZero 在值为 0 时跳；要表达“真时跳”，先对条件取 LogicNot。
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

/**
 * @brief 降低一条语句，返回该语句是否在所有路径上终止顺序控制流。
 * @param id 语句编号，必须在 unit_.statements 中。
 * @param target 当前目标函数。
 * @return CodeResult<bool>：Ok(true) 表示该语句之后顺序执行不可达（所有路径
 *   都经 return、break/continue 跳转或必然不落出的循环离开）；Ok(false) 表示
 *   存在落到下一条语句的路径；Err 表示 AST 无效、表达式降低失败、指令/标签/槽
 *   分配失败或循环外 break/continue。true 不区分“函数返回”和“跳转/死循环”。
 * @pre 语句及其子树有效；break/continue 只在 loops_ 非空的循环体内出现；
 *   调用方负责按返回的 bool 决定是否继续降低后续语句或补隐式返回。
 * @post 按 AST 顺序向 target 追加指令；Compound 遇到 Ok(true) 子语句立即停止，
 *   不再降低后续兄弟。循环体错误时先复制并弹出本层 LoopContext，再传播错误，
 *   因此失败后 loops_ 不残留本层上下文。成功路径上本函数新建并被引用的标签都会
 *   定义；不可达的 end/condition 标签可能定义后无人引用（verify 允许）。
 * @par 语句规则
 * - Compound：顺序降低；遇到 Ok(true) 立即返回 true；空块返回 false。
 * - Expression：空表达式跳过；非空降低并丢弃结果，返回 false。
 * - Return：有表达式追加 Ret(value)，否则 RetNoValue；返回 true。
 * - Declaration：为 VarDecl 分配新槽并登记 slots_，再降低初始化器并追加
 *   StoreSlot(初值, 目标槽, 槽类型)；返回 false。槽在初始化器降低前登记。
 * - If：以 jump_on_true=false 跳到 false_end（条件假时跳过 then）；降低 then；
 *   若 then 可落且存在 else，追加 Jmp end 跳过 else；定义 false_end 后降低 else，
 *   再按需定义 end。只有 then/else 都存在且都返回 true 才返回 true。
 * - While/Do：while 在 entry 检查条件，条件恒假时不降低 body；do 先执行 body，
 *   条件检查在 body 之后的 condition 标签。break 去 end，continue 去条件检查点
 *   （while 的 entry、for 的 step、do 的 condition）。while 始终返回 false；do
 *   在 body 必然终止且没有 break/continue 时返回 true。
 * - For：先降低 init（忽略其 bool 返回），定义 condition/step/end；条件恒假时
 *   跳过 body，定义 end 后返回 false；条件恒真（含没有 condition 的 for(;;)）且
 *   无 break 时省略 end 标签并返回 true；其余情况按需发射 step/increment/回边，
 *   定义 end 后返回 false。
 * - Break/Continue：要求 loops_ 非空，追加 Jmp 到最近循环的对应目标并置
 *   has_break/has_continue，返回 true。标记供循环判断哪些标签确实被引用。
 * @par 失败行为
 * 任何子步骤失败立即返回错误；此前追加的指令、已分配槽/标签不回滚。lower_stmt
 * 不做函数级终结补全，隐式返回由 lower_function 处理。循环外 break/continue 返回
 * invalid_argument；未知 StmtKind 由末尾的 result_out_of_range 兜底。
 * @warning 不检查 return 表达式类型/宽度与函数返回类型的匹配；条件、初始化器、
 *   循环条件等语句层表达式都按默认 reach=Always 降低，无法利用分支/循环的可达性
 *   跳过不可达语句或放宽 Required 模式诊断。终止性分析是保守的（无 else 的 if、
 *   while、恒真但带 break 的循环都返回 false），只用于省略死代码和决定隐式返回。
 * @see lower_expr, lower_jump, lower_function, LoopContext
 */
CodeResult<bool> IRBuilder::lower_stmt(StmtId id, IRFunction& target) {
    const Stmt* value = unit_.statements.get(id);
    if (!value) {
        return make_error_code(std::errc::invalid_argument);
    }

    switch (value->kind) {
        case StmtKind::Compound: {
            // 子语句一旦必然终止，块内后续语句不可达；不降低，也不为它们分配槽
            // 或检查其中的错误。
            for (const auto& child : unit_.statements.children(id)) {
                if (TRY(lower_stmt(child, target))) {
                    return CodeResult<bool>::Ok(true);
                }
            }
            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Expression: {
            if (value->expr.valid()) {
                // 空语句不产生指令；非空表达式的结果丢弃，但赋值等副作用指令保留。
                TRY_VOID(lower_expr_stack(value->expr, target));
            }

            return CodeResult<bool>::Ok(false);
        }
        case StmtKind::Return: {
            // 不检查表达式类型与函数返回类型是否兼容；无表达式 return 生成 RetNoValue。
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
            
            // 槽在降低初始化器前登记到 slots_：初始化器里的同名引用会绑定到本槽。
            // 分配/降低失败不回滚已分配的槽。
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
                    TRY_VOID(lower_expr_stack(loop.increment, target));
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

    const std::string name = TRY(function_link_name(fn));
    function.set_signature(name, fn.return_type, types);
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
        module.add_function(std::move(fn));
    }

    return CodeResult<IRModule>::Ok(std::move(module));
}
