#pragma once

#include "ast/id.hpp"
#include "lib/indexed_vector.hpp"
#include <string_view>

struct NamespaceDecl {
    std::string_view name;
    NamespaceId parent;

    constexpr bool is_global() const noexcept {
        return !parent.valid();
    }

    constexpr bool is_anonymous() const noexcept {
        return parent.valid() && name.empty();
    }
};

class NamespaceTable {
public:
    explicit NamespaceTable(
        std::pmr::memory_resource* mr =
            std::pmr::get_default_resource()
    ) : nodes_(mr) {
    (void)nodes_.append({
        .name = {},
        .parent = {}
    });
    }

    NamespaceId global() const noexcept {
        return NamespaceId{0};
    }

    NamespaceId find(
        NamespaceId parent,
        std::string_view name
    ) const noexcept {
        if (!nodes_.get(parent)) {
            return {};
        }

        const auto nodes = nodes_.values();

        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& decl = nodes[i];

            if (decl.parent == parent && decl.name == name) {
                return NamespaceId{static_cast<std::uint32_t>(i)};
            }
        }

        return {};
    }

    NamespaceId get_or_create(
        NamespaceId parent,
        std::string_view name
    ) {
        if (!nodes_.get(parent)) {
            return {};
        }
        const NamespaceId id = find(parent, name);

        if (id.valid()) {
            return id;
        }

        return nodes_.append({
            .name = name,
            .parent = parent
        });
    }

    const NamespaceDecl* get(NamespaceId id) const noexcept {
        if (!id.valid()) {
            return nullptr;
        }
        return nodes_.get(id);
    }
private:
    IndexedVector<NamespaceDecl, NamespaceId> nodes_;
};