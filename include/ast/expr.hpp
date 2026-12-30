#pragma once

#include "ast/id.hpp"
#include "lib/integer_value.hpp"
#include "lexer/token.hpp"
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

enum class ExprKind : std::uint8_t {
    Integer,
    Binary,
    Unary,
    DeclRef,
    Call,
};

struct Expr {
    struct Children {
        ExprId lhs;
        ExprId rhs;
    };

    struct CallData {
        FuncDeclId callee;
        std::uint32_t range_index;
    };

    // 只有 Call 需要实参区间。区间另存于 ExprTable，保持整个 Expr 为 16 字节。
    union {
        IntegerValue integer_value;
        Children children;
        VarDeclId declaration;
        CallData call;
    };
    ExprId first;  // 连续后序区间的起点。无效时必须沿子节点编号遍历。
    ExprKind kind;
    TokenKind op = TokenKind::Invalid;
};

constexpr bool should_short_circuit(
    TokenKind op,
    IntegerValue lhs
) noexcept {
    return (op == TokenKind::LogicalAnd && lhs == 0) ||
           (op == TokenKind::LogicalOr && lhs != 0);
}


// 编号只在所属表内有效。追加可能使借用的指针失效，但不会改变已有编号。
class ExprTable {
public:
    explicit ExprTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : nodes_(resource), arguments_(resource), argument_ranges_(resource), types_(resource) {}

    [[nodiscard]] std::size_t size() const noexcept { return nodes_.size(); }

    [[nodiscard]] const Expr* get(ExprId id) const noexcept {
        return id.index < nodes_.size() ? &nodes_[id.index] : nullptr;
    }

    TypeId type_of(ExprId id) const noexcept {
        return id.index < types_.size()
            ? types_[id.index]
            : TypeId{};
    }

    [[nodiscard]] ExprId integer(IntegerValue value, TypeId type) {
        return append(Expr{.integer_value = value, .first = next_id(), .kind = ExprKind::Integer}, type);
    }

    [[nodiscard]] ExprId decl_ref(
        VarDeclId declaration,
        TypeId type
    ) {
        if (!declaration.valid() || !type.valid()) {
            return {};
        }
        return append(Expr{.declaration = declaration, .first = next_id(), .kind = ExprKind::DeclRef}, type);
    }

    [[nodiscard]] ExprId unary(TokenKind op, ExprId rhs, TypeId type) {
        const Expr* right = get(rhs);
        if (!right) return {};
        const ExprId first = rhs.index + 1 == size() ? right->first : ExprId{};
        return append(Expr{.children = {{}, rhs}, .first = first, .kind = ExprKind::Unary, .op = op}, type);
    }

    [[nodiscard]] ExprId binary(TokenKind op, ExprId lhs, ExprId rhs, TypeId type) {
        const Expr* left = get(lhs);
        const Expr* right = get(rhs);
        if (!left || !right) return {};

        // 只有 [左子树][右子树][父节点] 紧邻时，整段才可以顺序扫描。
        ExprId first;

        // 是否可能短路
        const bool short_circuit =
            op == TokenKind::LogicalAnd ||
            op == TokenKind::LogicalOr;

        if (!short_circuit &&
            right->first.valid() &&
            lhs.index + 1 == right->first.index &&
            rhs.index + 1 == size()) {
            first = left->first;
        }
        return append(Expr{.children = {lhs, rhs}, .first = first, .kind = ExprKind::Binary, .op = op}, type);
    }

    // arguments 由调用方提供，不能借用本表即将扩容的 arguments_。
    [[nodiscard]] ExprId call(
        FuncDeclId callee,
        std::span<const ExprId> arguments,
        TypeId return_type
    ) {
        constexpr auto limit = ExprId::invalid;
        if (!callee.valid() || !return_type.valid() || !next_id().valid() ||
            arguments.size() > limit - arguments_.size()) {
            return {};
        }
        for (ExprId arg : arguments) {
            if (!get(arg)) return {};
        }

        // 先收齐本次调用的直接实参。内层调用已经有自己的区间。
        const auto range = static_cast<std::uint32_t>(argument_ranges_.size());
        const auto offset = static_cast<std::uint32_t>(arguments_.size());
        const auto count = static_cast<std::uint32_t>(arguments.size());
        arguments_.insert(arguments_.end(), arguments.begin(), arguments.end());
        argument_ranges_.push_back({offset, count});
        return append(Expr{
            .call = {callee, range},
            .first = {},
            .kind = ExprKind::Call
        }, return_type);
    }

    // 借用到下次追加调用节点为止。
    [[nodiscard]] std::span<const ExprId> arguments(
        ExprId id
    ) const noexcept {
        const Expr* node = get(id);
        if (!node || node->kind != ExprKind::Call) return {};
        const auto range = argument_ranges_[node->call.range_index];
        return std::span<const ExprId>{arguments_}.subspan(range.offset, range.count);
    }

    [[nodiscard]] bool try_fold_short_circuit(ExprId id) noexcept {
        const Expr* node = get(id);
        if (!node || node->kind != ExprKind::Binary) return false;

        const Expr* lhs = get(node->children.lhs);
        if (!lhs || lhs->kind != ExprKind::Integer) return false;

        if (!should_short_circuit(node->op, lhs->integer_value)) {
            return false;
        }

        nodes_[id.index] = Expr{
            .integer_value = lhs->integer_value != 0,
            .first = id,
            .kind = ExprKind::Integer
        };

        return true;
    }

    // 只能自底向上归约。祖先的扫描区间内可以留下旧整数，不能留下已不可达的运算。
    [[nodiscard]] bool replace_with_integer(ExprId id, IntegerValue value) noexcept {
        const Expr* node = get(id);
        if (!node) return false;
        if (node->kind == ExprKind::DeclRef ||
            node->kind == ExprKind::Call) {
            return false;
        }
        if (node->kind == ExprKind::Unary ||
            node->kind == ExprKind::Binary) {
            if (nodes_[node->children.rhs.index].kind != ExprKind::Integer) return false;
            if (node->kind == ExprKind::Binary &&
                nodes_[node->children.lhs.index].kind != ExprKind::Integer) return false;
        }
        nodes_[id.index] = Expr{.integer_value = value, .first = id, .kind = ExprKind::Integer};
        return true;
    }

private:
    [[nodiscard]] ExprId next_id() const noexcept {
        return ExprId{static_cast<std::uint32_t>(nodes_.size())};
    }

    ExprId append(Expr node, TypeId type = {}) {
        const ExprId id = next_id();
        if (!id.valid()) return {};
        nodes_.push_back(node);
        types_.push_back(type);
        return id;
    }

    struct ArgumentRange {
        std::uint32_t offset;
        std::uint32_t count;
    };

    std::pmr::vector<Expr> nodes_;
    std::pmr::vector<ExprId> arguments_;
    std::pmr::vector<ArgumentRange> argument_ranges_;
    std::pmr::vector<TypeId> types_;
};
