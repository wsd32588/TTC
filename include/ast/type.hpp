#pragma once

#include <cstdint>
#include <memory_resource>
#include "ast/id.hpp"
#include "ast/builtin_type.hpp"
enum class TypeKind : std::uint8_t {
    Pointer,
    Array,
    Function,
    Record,
};

struct Type {
    TypeKind kind;
    TypeId base;
};

class TypeTable {
public:
    explicit TypeTable(
        std::pmr::memory_resource* mr =
            std::pmr::get_default_resource()
    ) : types_(mr){}

    [[nodiscard]] TypeId pointer_to(TypeId base) {
        if (!base.valid()) {
            return {};
        }
        for (std::size_t i = 0; i < types_.size(); ++i) {
            const auto& type = types_[i];

            if (type.kind == TypeKind::Pointer &&
                type.base == base) {
                return TypeId{
                    static_cast<std::uint32_t>(i)
                    + ast::builtin_type_count
                };
            }
        }
        const TypeId id{
            static_cast<std::uint32_t>(types_.size())
            + ast::builtin_type_count
        };

        types_.push_back({
            .kind = TypeKind::Pointer,
            .base = base
        });

        return id;
    }

    [[nodiscard]] TypeId pointee(TypeId id) const noexcept {
        const Type* type = get(id);
        return type && type->kind == TypeKind::Pointer
            ? type->base
            : TypeId{};
    }

    [[nodiscard]] bool is_pointer(TypeId id) const noexcept {
        const Type* type = get(id);
        return type && type->kind == TypeKind::Pointer;
    }

    [[nodiscard]] const Type* get(TypeId id) const noexcept {
        if (!id.valid()) {
            return nullptr;
        }

        const auto index = id.index - ast::builtin_type_count;
        if (index >= types_.size()) {
            return nullptr;
        }
        return &types_[index];
    }

private:
    std::pmr::vector<Type> types_;
};