#pragma once

#include "ast/id.hpp"
#include "lib/indexed_vector.hpp"

#include <cstdint>
#include <memory_resource>
#include <span>
#include <string_view>

enum class VarKind : std::uint8_t {
    Parameter,
    Local,
    Field,
};

struct VarDecl {
    std::string_view name;
    TypeId type;
    VarKind kind;
    VarDeclId object{}; // 只有标量化的字段才有所属对象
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

    // 一次追加同一对象的全部字段。只有对象本身参与 Scope 名字查找。
    [[nodiscard]] bool add_fields(VarDeclId object, std::span<const std::string_view> names) {
        if (!get(object) || object.index + 1 != size()) return false;
        for (auto name : names) {
            if (!declarations_.append({name, ast::int_type, VarKind::Field, object}).valid())
                return false;
        }
        return true;
    }

    [[nodiscard]] VarDeclId field(VarDeclId object, std::string_view name) const noexcept {
        if (!get(object)) return {};
        for (VarDeclId id{object.index + 1}; const auto* var = get(id); ++id.index) {
            if (var->object != object) break;
            if (var->name == name) return id;
        }
        return {};
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return declarations_.size();
    }
private:
    IndexedVector<VarDecl, VarDeclId> declarations_;
};
