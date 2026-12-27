#pragma once

#include "ast/id.hpp"
#include "lib/indexed_vector.hpp"

#include <cstdint>
#include <memory_resource>
#include <string_view>

enum class VarKind : std::uint8_t {
    Parameter,
    Local,
};

struct VarDecl {
    std::string_view name;
    TypeId type;
    VarKind kind;
};

class VarDeclTable {
public:
    explicit VarDeclTable(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    )
        : declarations_(mr) {}

    [[nodiscard]] VarDeclId add(
        std::string_view name,
        TypeId type,
        VarKind kind
    ) {
        if (name.empty() || !type.valid()) {
            return {};
        }
        return declarations_.append({name, type, kind});
    }

    [[nodiscard]] const VarDecl* get(
        VarDeclId id
    ) const noexcept {
        return declarations_.get(id);
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return declarations_.size();
    }
private:
    IndexedVector<VarDecl, VarDeclId> declarations_;
};
