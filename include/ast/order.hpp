#pragma once

#include <cstdint>
#include "expr.hpp"
#include "result.hpp"

struct Expr;
using NodeId = uint32_t;
constexpr NodeId INVALID_NODE = UINT32_MAX;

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

// 核心模板：Order 在编译期确定，F 是任意回调（Lambda / 函数对象）
template <TraversalOrder Order, typename F>
CodeResult<void> traverse_ast(const Expr* node, F&& visitor) {
    if (node == nullptr) {
        return CodeResult<void>::Ok();
    }

    auto visit = [&](auto... event) -> CodeResult<void> {
        using R = decltype(visitor(node, event...));

        if constexpr (std::is_void_v<R>) {
            visitor(node, event...);
            return CodeResult<void>::Ok();
        } else {
            static_assert(std::same_as<R, CodeResult<void>>);
            return visitor(node, event...);
        }
    };

    // 前序,进入节点时立即访问
    if constexpr (Order == TraversalOrder::PreOrder) {
        TRY_VOID(visit());
    } else if constexpr (Order == TraversalOrder::Events) {
        TRY_VOID(visit(VisitEvent::Enter));
    }

    TRY_VOID(traverse_ast<Order>(node->lhs, visitor));

    if constexpr (Order == TraversalOrder::InOrder) {
        TRY_VOID(visit());
    } else if constexpr (Order == TraversalOrder::Events) {
        TRY_VOID(visit(VisitEvent::Between));
    }

    TRY_VOID(traverse_ast<Order>(node->rhs, visitor));

    if constexpr (Order == TraversalOrder::PostOrder) {
        return visit();
    } else if constexpr (Order == TraversalOrder::Events) {
        return visit(VisitEvent::Leave);
    }

    return CodeResult<void>::Ok();
}