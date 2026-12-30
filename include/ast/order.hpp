#pragma once

#include "ast/expr.hpp"
#include "lib/result.hpp"

#include <concepts>
#include <cstdint>
#include <system_error>
#include <vector>

enum class TraversalOrder : std::uint8_t {
    PreOrder,
    InOrder,
    PostOrder,
    Events
};

enum class VisitEvent : std::uint8_t {
    Enter,
    Between,
    Leave
};

// 工作栈只保存编号。深表达式的打印也不依赖 C++ 调用栈深度。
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
