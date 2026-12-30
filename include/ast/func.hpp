#pragma once

#include "ast/id.hpp"

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

// 名字借用 Token 的文本，源码和预处理器的存储需要在读取 AST 时仍然有效。
struct FunctionDecl {
    std::string_view name;
    TypeId return_type;
    std::uint32_t param_offset;
    std::uint32_t param_count;
    StmtId body;  // 指向 StmtTable 中的 Compound 节点
    NamespaceId namespace_id;
};

class FuncTable {
public:
    explicit FuncTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : functions_(resource), params_(resource) {}

    // 每个函数占一行。形参从表外的临时数组复制到 params_，追加后用编号重新取视图。
    [[nodiscard]] FuncDeclId add_function(
        std::string_view name,
        TypeId return_type,
        std::span<const VarDeclId> params,
        StmtId body,
        NamespaceId namespace_id
    ) {
        constexpr auto max = std::numeric_limits<std::uint32_t>::max();
        if (!return_type.valid() || !body.valid()) return {};
        if (functions_.size() >= FuncDeclId::invalid ||
            params_.size() > max || params.size() > max - params_.size()) {
            return {};
        }

        const FuncDeclId id{static_cast<std::uint32_t>(functions_.size())};
        const auto offset = static_cast<std::uint32_t>(params_.size());
        params_.insert(params_.end(), params.begin(), params.end());
        functions_.push_back(FunctionDecl{
            .name = name,
            .return_type = return_type,
            .param_offset = offset,
            .param_count = static_cast<std::uint32_t>(params.size()),
            .body = body,
            .namespace_id = namespace_id
        });
        return id;
    }

    template<typename Visitor>
    void for_each_named(
        NamespaceId ns,
        std::string_view name,
        Visitor&& visitor
    ) const {
        if (ns.is_invalid() || name.empty()) {
            return;
        }

        for (std::size_t i = 0; i < functions_.size(); ++i) {
            const auto& func = functions_[i];
            if (func.name == name &&
                func.namespace_id == ns) {
                visitor(
                    FuncDeclId{static_cast<std::uint32_t>(i)},
                    func
                );
            }
        }

        return;
    }

    [[nodiscard]]FuncDeclId find(
        NamespaceId ns,
        std::string_view name
    ) const noexcept {
        if (ns.is_invalid() || name.empty()) {
            return {};
        }

        for (std::size_t i = 0; i < functions_.size(); ++i) {
            const auto& func = functions_[i];
            if (func.name == name &&
                func.namespace_id == ns) {
                return FuncDeclId{.index = static_cast<std::uint32_t>(i)};
            }
        }

        return {};
    }

    [[nodiscard]] const FunctionDecl* get(FuncDeclId id) const noexcept {
        return id.index < functions_.size() ? &functions_[id.index] : nullptr;
    }

    [[nodiscard]] std::span<const VarDeclId> params(FunctionDecl decl) const noexcept {
        return std::span<const VarDeclId>{params_}.subspan(decl.param_offset, decl.param_count);
    }

    [[nodiscard]] std::span<const VarDeclId> params(FuncDeclId id) const noexcept {
        const FunctionDecl* fn = get(id);
        if (!fn) return {};
        return std::span<const VarDeclId>{params_}.subspan(fn->param_offset, fn->param_count);
    }

    [[nodiscard]] std::span<const FunctionDecl> top_level() const noexcept {
        return functions_;
    }

private:
    std::pmr::vector<FunctionDecl> functions_;
    std::pmr::vector<VarDeclId> params_;
};
