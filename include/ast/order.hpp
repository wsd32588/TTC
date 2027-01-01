/**
 * @file order.hpp
 * @brief 用显式工作栈遍历表达式树（前序、中序、后序和事件序列）。
 *
 * @par 数据所有权
 * 不拥有 ExprTable：table 只借用来读取节点；工作栈 std::vector<Frame> 在每次
 * traverse_ast 调用中局部创建并销毁；visitor 借用调用方。遍历不修改表，不持有
 * 跨调用状态。它不依赖 Expr::first，也不保存节点地址，因此适用于连续区间无效
 * 的树、共享子树和 Call 节点。
 *
 * @par 与其他模块的关系
 * Parser::dump_expr 使用本文件生成 Prefix/Infix/Postfix/SExpr 文本；求值器和
 * IRBuilder 有自己的栈式遍历；Expr::first 是常量折叠的顺序扫描快路径，本文件
 * 是始终可用的按边遍历实现。Call 的实参经 ExprTable::arguments() 取得。
 *
 * @par 设计约束
 * 不使用 C++ 递归，深表达式不会耗尽调用栈；节点存在性在访问时检查，缺失节点
 * 返回 std::errc::invalid_argument。visitor 返回 void 或 CodeResult<void>，后者
 * 出错时立即停止并原样返回错误。遍历期间不要修改表，否则当前节点引用或实参
 * span 会失效。共享子树会按边被重复访问。
 */
#pragma once

#include "ast/expr.hpp"
#include "lib/result.hpp"

#include <concepts>
#include <cstdint>
#include <system_error>
#include <vector>

/// 遍历顺序；Events 使用 VisitEvent 在每个阶段访问。
enum class TraversalOrder : std::uint8_t {
    PreOrder,  ///< 先序：父节点在子节点之前访问。
    InOrder,   ///< 中序：二元节点在左右子树之间访问；Unary/Call 的 Between 位置见 traverse_ast。
    PostOrder, ///< 后序：子节点在父节点之前访问。
    Events     ///< 事件序列：按 Enter/Between/Leave 访问每个节点。
};

/**
 * @brief Events 遍历的阶段。
 *
 * Binary 依次收到 Enter（进入时）、Between（左子树之后、右子树之前）和 Leave
 * （离开时）；Unary 在 rhs 之前收到 Between；Call 在实参之前收到 Between；叶子
 * 节点三个阶段都会收到。
 */
enum class VisitEvent : std::uint8_t {
    Enter,   ///< 进入节点、访问子节点之前。
    Between, ///< 左子树之后、右子树或实参之前；Unary 和 Call 也在此阶段。
    Leave    ///< 子节点访问完成、离开节点时。
};

// 工作栈只保存编号和访问阶段，不保存节点指针；深表达式的打印也不依赖 C++ 调用栈深度。
/**
 * @brief 迭代遍历以 root 为根的表达式树，并按 Order 调用 visitor。
 * @tparam Order 遍历顺序；Events 时将 VisitEvent 传给 visitor，其余顺序只在对应
 *         阶段调用一次。
 * @tparam F visitor 类型；必须能以 `(ExprId, const Expr&)` 或 `(const Expr&)`
 *         调用（Order == Events 时额外接收 VisitEvent），返回 void 或 CodeResult<void>。
 * @param table 要遍历的只读表达式表。
 * @param root 起始表达式编号。
 * @param visitor 访问回调；返回 void 时继续遍历，返回 CodeResult<void> 时在失败处停止。
 * @return 成功返回 Ok；缺少 root 或子节点时返回 std::errc::invalid_argument；
 *         visitor 返回的错误原样传播。
 * @pre root 应为 table 中的节点；遍历期间不要追加或替换 table 节点。
 * @post 不修改 table；只可能调用 visitor 并产生其副作用。
 * @par Algorithm 用 Frame{ExprId, VisitEvent} 的显式工作栈模拟递归：Enter 阶段
 *       Binary 先压入 lhs；Between 阶段 Unary/Binary 压入 rhs，Call 把实参按逆序
 *       压栈，使它们在 Between 访问之后按源码顺序出栈；Leave 阶段弹出当前帧。
 *       指定 Order 只在对应阶段调用 visitor，Events 三个阶段都调用。Call 没有
 *       语法树子节点，只遍历它的实参；callee 不出现在遍历节点中。
 * @par Complexity 时间 O(V)，V 为按边展开后的节点访问次数（共享子树会重复访问）；
 *       工作栈深度 O(树高 + 单次调用的最大实参数)。
 * @warning 不检测环；由 ExprTable 工厂构造的节点是无环的。visitor 若通过其他
 *          路径修改表，当前节点引用、实参 span 和后续遍历结果都会失效。
 * @see ExprTable::arguments, Expr::first
 */
template <TraversalOrder Order, typename F>
CodeResult<void> traverse_ast(const ExprTable& table, ExprId root, F&& visitor) {
    struct Frame {
        ExprId id;
        VisitEvent event = VisitEvent::Enter;
    };

    auto visit = [&](ExprId id, const Expr& node, auto... event) -> CodeResult<void> {
        auto call = [&]() -> decltype(auto) {
            if constexpr (
                std::invocable<F&, ExprId, const Expr&, decltype(event)...>
            ) {
                return visitor(id, node, event...);
            } else {
                return visitor(node, event...);
            }
        };

        using R = decltype(call());
        
        if constexpr (std::same_as<R, void>) {
            call();
            return CodeResult<void>::Ok();
        } else {
            static_assert(std::same_as<R, CodeResult<void>>);
            return call();
        }
    
    };

    std::vector<Frame> work{{root}};
    while (!work.empty()) {
        Frame& frame = work.back();
        const ExprId id = frame.id;
        const Expr* node = table.get(id);
        if (!node) return std::make_error_code(std::errc::invalid_argument);

        const VisitEvent event = frame.event;
        ExprId child;
        switch (event) {
        case VisitEvent::Enter:
            frame.event = VisitEvent::Between;
            if (node->kind == ExprKind::Binary) child = node->children.lhs;
            break;
        case VisitEvent::Between:
            frame.event = VisitEvent::Leave;
            if (node->kind == ExprKind::Unary ||
                node->kind == ExprKind::Binary) child = node->children.rhs;
            break;
        case VisitEvent::Leave:
            work.pop_back();
            break;
        }

        if constexpr (Order == TraversalOrder::Events) {
            TRY_VOID(visit(id, *node, event));
        } else if ((Order == TraversalOrder::PreOrder && event == VisitEvent::Enter) ||
                   (Order == TraversalOrder::InOrder && event == VisitEvent::Between) ||
                   (Order == TraversalOrder::PostOrder && event == VisitEvent::Leave)) {
            TRY_VOID(visit(id, *node));
        }
        if (event == VisitEvent::Between && node->kind == ExprKind::Call) {
            // 调用在 Between 访问函数名，随后按源码顺序访问所有实参。
            const auto args = table.arguments(id);
            for (auto it = args.rbegin(); it != args.rend(); ++it) {
                work.push_back({*it});
            }
        } else if (child.valid()) {
            work.push_back({child});
        }
    }
    return CodeResult<void>::Ok();
}
