#pragma once

#include "ast/id.hpp"

#include <limits>
#include <memory_resource>
#include <span>
#include <vector>

enum class StmtKind : std::int8_t {
    Return,
    Expression,
    Compound,
    Declaration,
    If,
    While,
    For,
    Do,
    Continue,
    Break,
};

struct IfStmt {
    ExprId condition;
    StmtId then_branch;
    StmtId else_branch;
};

struct ForStmt {
    StmtId init;
    ExprId condition;
    ExprId increment;
    StmtId body;
};

struct WhileStmt {
    ExprId condition;
    StmtId body;
};

struct DeclStmt {
    VarDeclId declaration;
    ExprId initializer;
};

struct StmtRange {
    std::uint32_t offset;
    std::uint32_t count;
};

struct Stmt {
    StmtKind kind;

    // 要么是表达式，要么就是接的子树
    union{
        ExprId expr;
        StmtRange body;
        DeclStmt decl;
        IfStmt if_data;
        WhileStmt while_data;
        ForStmt for_data;
    };
};

class StmtTable {
public:
    explicit StmtTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : nodes_(resource), children_(resource) {}

    [[nodiscard]] StmtId return_stmt(ExprId expr) {
        return append(Stmt{
            .kind = StmtKind::Return,
            .expr = expr
        });
    }
    [[nodiscard]] StmtId expressions(ExprId expr) {
        return append(Stmt{
            .kind = StmtKind::Expression,
            .expr = expr,
        });
    }
    [[nodiscard]] StmtId compound(
        std::span<const StmtId> children
    ) {
        for (StmtId id : children) {
            if (!get(id)) {
                return {};
            }
        }
        constexpr auto max = std::numeric_limits<std::uint32_t>::max();

        if (nodes_.size() >= StmtId::invalid || children_.size() > max ||
            children.size() > max - children_.size()) {
            return {};
        }

        const auto offset = static_cast<std::uint32_t>(children_.size());
        const auto count = static_cast<std::uint32_t>(children.size());

        children_.insert(children_.end(), children.begin(), children.end());

        return append(Stmt{
            .kind = StmtKind::Compound,
            .body = StmtRange{
                .offset = offset,
                .count = count,
            },
        });
    }

    [[nodiscard]] StmtId if_stmt(
        ExprId condition,
        StmtId then_branch,
        StmtId else_branch = {}
    ) {
        if (!condition.valid() || !get(then_branch)) {
            return {};
        }

        if (else_branch.valid() && !get(else_branch)) {
            return {};
        }

        return append({
            .kind = StmtKind::If,
            .if_data = {
                .condition = condition,
                .then_branch = then_branch,
                .else_branch = else_branch
            }
        });
    }

    [[nodiscard]] StmtId while_stmt(
        ExprId condition,
        StmtId body
    ) {
        if (condition.is_invalid() || !get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::While,
            .while_data = {
                .condition = condition,
                .body = body
            }
        });
    }

    [[nodiscard]] StmtId do_stmt(
        ExprId condition,
        StmtId body
    ) {
        if (condition.is_invalid() || !get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::Do,
            .while_data = {
                .condition = condition,
                .body = body
            }
        });
    }

    [[nodiscard]] StmtId for_stmt(
        StmtId init,
        ExprId condition,
        ExprId increment,
        StmtId body
    ) noexcept{
        if (init.valid() && !get(init)) {
            return {};
        }
        if (!get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::For,
            .for_data = {
                .init = init,
                .condition = condition,
                .increment = increment,
                .body = body
            }
        });
    }

    [[nodiscard]] StmtId loop_jump(StmtKind kind) {
        if (kind != StmtKind::Break && kind != StmtKind::Continue) {
            return {};
        }
        // 目标由 IRBuilder 根据最近一层循环确定。
        return append({.kind = kind, .expr = {}});
    }

    [[nodiscard]]
    StmtId declaration(
        VarDeclId id,
        ExprId initializer
    ) {
        return append(Stmt{
            .kind = StmtKind::Declaration,
            .decl{
                .declaration = id,
                .initializer = initializer
            } 
        });
    }

    [[nodiscard]] const Stmt* get(StmtId id) const noexcept {
        return id.index < nodes_.size() ? &nodes_[id.index] : nullptr;
    }

    [[nodiscard]] std::span<const StmtId> children(
        StmtId id
    ) const noexcept {
        const Stmt* stmt = get(id);
        if (stmt == nullptr || stmt->kind != StmtKind::Compound) {
            return {};
        }

        const std::size_t offset = stmt->body.offset;
        const std::size_t count = stmt->body.count;
        if (offset > children_.size() || count > children_.size() - offset) {
            return {};
        }

        return std::span<const StmtId>{
            children_.data() + offset,
            count,
        };
    }
private:
    StmtId append(Stmt node) {
        const StmtId id{
            static_cast<std::uint32_t>(nodes_.size())
        };

        if (!id.valid()) {
            return {};
        }

        nodes_.push_back(node);
        return id;
    }

    std::pmr::vector<Stmt> nodes_;
    std::pmr::vector<StmtId> children_;
};
