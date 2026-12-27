#pragma once

#include <cstdint>
#include <memory_resource>
#include <string_view>
#include <utility>
#include <vector>
#include "ast/id.hpp"
#include "ast/builtin_type.hpp"
enum class TypeKind : std::uint8_t {
    Pointer,
    Array,
    Function,
    Record,
    Enum,
};

struct Type {
    TypeKind kind;
    TypeId base; // 指针的目标类型，或枚举对象的整数表示。
};

// C 的 struct 和 enum 共用标签名字空间。第一版只接受文件作用域定义。
struct TagDecl {
    std::string_view name;
    TypeId type;
    std::vector<std::string_view> fields; // 声明顺序，当前只允许 int 字段
};

class TypeTable {
public:
    explicit TypeTable(
        std::pmr::memory_resource* mr =
            std::pmr::get_default_resource()
    ) : types_(mr), tags_(mr) {}

    [[nodiscard]] const TagDecl* find_tag(std::string_view name) const noexcept {
        for (const auto& tag : tags_) {
            if (tag.name == name) return &tag;
        }
        return nullptr;
    }

    [[nodiscard]] bool define_tag(std::string_view name, Type type,
                                  std::vector<std::string_view> fields = {}) {
        if (name.empty() || find_tag(name) ||
            types_.size() >= TypeId::invalid - ast::builtin_type_count) return false;
        const TypeId id{ast::builtin_type_count + static_cast<std::uint32_t>(types_.size())};
        types_.push_back(type);
        tags_.push_back({name, id, std::move(fields)});
        return true;
    }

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
    std::pmr::vector<TagDecl> tags_;
};
