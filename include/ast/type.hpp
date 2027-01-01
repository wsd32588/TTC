/**
 * @file type.hpp
 * @brief 动态类型、标签声明和 TypeTable（内置/动态 TypeId 的分界）。
 *
 * @par 数据所有权
 * TypeTable 拥有 types_（非内置 Type 行）和 tags_（TagDecl 行），两者使用构造时
 * 传入的 memory_resource；每个 TagDecl::fields 是独立的 std::vector（默认分配器，
 * 不使用该 pmr 资源）。TagDecl::name、TagDecl::fields 中的 string_view 借用源码
 * 文本，不拥有文本。内置类型不在本表中占记录，它们是
 * ast/id.hpp 定义的 TypeId [0, builtin_type_count) 一段；TypeTable 动态分配的
 * 类型从 builtin_type_count 开始，按追加顺序编号。
 *
 * @par 与其他模块的关系
 * Parser 用 pointer_to 创建/复用指针类型，用 define_tag 登记 struct/enum 标签；
 * VarDecl、FunctionDecl、ExprTable 的 types_ 和 IRFunction 都保存 TypeId；
 * sema/type_view 与 platform::type_info 按内置 TypeId 解析整数类型和布局；
 * ABI mangle 从动态 TypeId 沿 Pointer::base 回溯到内置类型；类型布局和 sizeof
 * 不属于 TypeTable。
 *
 * @par 设计约束
 * get() 只接受动态 TypeId，内置 TypeId 返回 nullptr；内置与动态由
 * ast::is_builtin_type 区分。struct 和 enum 共用 C 的标签名字空间（同名不同类型
 * 也会冲突），当前只接受文件作用域定义。TypeId 稳定，但追加可能使 get() 和
 * find_tag() 返回的指针失效。当前只构造 Pointer、Record 和 Enum；Array/Function
 * 枚举值尚无构造入口。define_tag 在追加前检查容量；pointer_to 没有同样的容量
 * 保护，见该函数警告。
 */
#pragma once

#include <cstdint>
#include <memory_resource>
#include <string_view>
#include <utility>
#include <vector>
#include "ast/id.hpp"
#include "ast/builtin_type.hpp"
/// 动态类型种类；当前 TypeTable 只构造 Pointer、Record 和 Enum。
enum class TypeKind : std::uint8_t {
    Pointer,  ///< 指针类型；base 为目标类型。
    Array,    ///< 数组类型；尚无构造入口。
    Function, ///< 函数类型；尚无构造入口。
    Record,   ///< struct 标签类型；字段名在 TagDecl::fields，base 无效。
    Enum,     ///< enum 标签类型；base 为枚举对象使用的整数表示。
};

/// 动态类型节点；base 的含义由 kind 决定。
struct Type {
    TypeKind kind; ///< 类型种类。
    TypeId base;   ///< Pointer 的目标类型，或 Enum 对象的整数表示；Record 保持无效。
};

// C 的 struct 和 enum 共用标签名字空间。第一版只接受文件作用域定义。
struct TagDecl {
    std::string_view name;               ///< 标签名；借用源码文本。
    TypeId type;                         ///< 标签对应的动态 TypeId。
    std::vector<std::string_view> fields; ///< 声明顺序的字段名；当前只允许 int 字段，enum 为空。
};

/**
 * @brief 一个翻译单元内的动态类型和 struct/enum 标签表。
 *
 * @par 数据所有权
 * 拥有 types_ 和 tags_；内存来自构造时传入的 memory_resource。Type 只保存种类和
 * base 编号，TagDecl 保存借用的标签名/字段名以及动态 TypeId；不拥有名字文本或
 * 类型布局。
 *
 * @par 编号与失效
 * 内置类型占用 TypeId [0, builtin_type_count)，不在此表；动态 TypeId 从
 * builtin_type_count 开始按 types_ 下标分配。TypeId 稳定且不复用；追加可能使
 * types_/tags_ 扩容，get() 和 find_tag() 返回的指针在后续追加后可能失效。
 *
 * @par 追加失败约定
 * define_tag 在 name 为空、标签已存在或动态编号容量不足时返回 false，不修改两表；
 * pointer_to 在 base 无效时返回无效 TypeId，否则复用已有 Pointer 或追加一个新
 * 类型。两者都不检查和构造语义有关的字段约束（例如 type.kind、字段重名）。
 */
class TypeTable {
public:
    explicit TypeTable(
        std::pmr::memory_resource* mr =
            std::pmr::get_default_resource()
    ) : types_(mr), tags_(mr) {}

    /// 按标签名线性查找；返回首个同名标签，未找到返回 nullptr。指针借用 tags_，追加后可能失效。
    [[nodiscard]] const TagDecl* find_tag(std::string_view name) const noexcept {
        for (const auto& tag : tags_) {
            if (tag.name == name) return &tag;
        }
        return nullptr;
    }

    /**
     * @brief 登记文件作用域的 struct/enum 标签并分配动态 TypeId。
     * @param name 标签名；空名字导致失败。
     * @param type 要登记的 Type；调用方应使用 TypeKind::Record 或 TypeKind::Enum。
     * @param fields 字段名，按声明顺序保存；默认空。
     * @return 成功 true；名字为空、同名标签已存在或动态编号容量不足时 false。
     * @pre name 与 fields 中的名字借用调用方文本，在读取 TagDecl 期间必须有效。
     * @post 成功时追加一个 Type 到 types_、一个 TagDecl 到 tags_，新 TypeId =
     *       builtin_type_count + 追加前 types_.size()；失败时不改变两表。
     * @par Algorithm 先检查 find_tag(name) 与容量上限，再追加。
     * @par Complexity O(tags_.size()) 查找，追加均摊 O(1)。
     * @warning 不校验 type.kind/base 或字段是否重复；struct 和 enum 共享标签
     *          名字空间，同名不同类型标签也会被拒绝。
     */
    [[nodiscard]] bool define_tag(std::string_view name, Type type,
                                  std::vector<std::string_view> fields = {}) {
        if (name.empty() || find_tag(name) ||
            types_.size() >= TypeId::invalid - ast::builtin_type_count) return false;
        const TypeId id{ast::builtin_type_count + static_cast<std::uint32_t>(types_.size())};
        types_.push_back(type);
        tags_.push_back({name, id, std::move(fields)});
        return true;
    }

    /**
     * @brief 返回指向 base 的 Pointer 类型，必要时创建。
     * @param base 目标类型；无效时返回无效 TypeId。
     * @return 已有或新分配的 Pointer TypeId；base 无效时返回无效 TypeId。
     * @post 同一 base 在本表中最多对应一个 Pointer TypeId（线性去重）；base 可以是
     *       内置或动态类型，因此支持多级指针。
     * @par Algorithm 先扫描 types_ 找 kind == Pointer 且 base 相同的项，找到则复用；
     *       否则追加一个 Pointer 类型并返回新编号。
     * @par Complexity O(types_.size())。
     * @warning 与 define_tag 不同，本函数在追加前没有检查 uint32 动态编号上限；
     *          动态编号达到上限时行为不再安全（正常规模不会触达）。返回的 TypeId
     *          可长期保存，但追加可能使既有 Type 指针失效。
     */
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

    /// 返回 Pointer 的目标类型；不是本表动态 Pointer（含内置类型、非指针、无效编号）时返回无效 TypeId。
    [[nodiscard]] TypeId pointee(TypeId id) const noexcept {
        const Type* type = get(id);
        return type && type->kind == TypeKind::Pointer
            ? type->base
            : TypeId{};
    }

    /// 判断是否为 TypeTable 动态分配的 Pointer 类型；内置类型返回 false。
    [[nodiscard]] bool is_pointer(TypeId id) const noexcept {
        const Type* type = get(id);
        return type && type->kind == TypeKind::Pointer;
    }

    /**
     * @brief 按动态 TypeId 取 Type 节点。
     * @return 仅当 id 是 types_ 范围内的动态编号时返回指针；内置编号、无效编号或
     *         越界编号返回 nullptr。
     * @warning 返回的指针借用 types_，后续 define_tag/pointer_to 追加可能使其失效。
     */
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
    std::pmr::vector<Type> types_;     ///< 动态类型行；动态 TypeId 的 index 减去内置数量后即下标。
    std::pmr::vector<TagDecl> tags_;   ///< struct/enum 标签声明。
};
