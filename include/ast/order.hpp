#pragma once

#include "ast/expr.hpp"
#include "result.hpp"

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

    auto visit = [&](const Expr& node, auto... event) -> CodeResult<void> {
        using R = decltype(visitor(node, event...));
        if constexpr (std::same_as<R, void>) {
            visitor(node, event...);
            return CodeResult<void>::Ok();
        } else {
            static_assert(std::same_as<R, CodeResult<void>>);
            return visitor(node, event...);
        }
    };

    std::vector<Frame> work{{root}};
    while (!work.empty()) {
        Frame& frame = work.back();
        const Expr* node = table.get(frame.id);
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
            if (node->kind != ExprKind::Integer) child = node->children.rhs;
            break;
        case VisitEvent::Leave:
            work.pop_back();
            break;
        }

        if constexpr (Order == TraversalOrder::Events) {
            TRY_VOID(visit(*node, event));
        } else if ((Order == TraversalOrder::PreOrder && event == VisitEvent::Enter) ||
                   (Order == TraversalOrder::InOrder && event == VisitEvent::Between) ||
                   (Order == TraversalOrder::PostOrder && event == VisitEvent::Leave)) {
            TRY_VOID(visit(*node));
        }
        if (child.valid()) work.push_back({child});
    }
    return CodeResult<void>::Ok();
}
