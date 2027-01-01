/**
 * @file id.hpp
 * @brief AST 各表的强类型编号与内置类型 TypeId 常量。
 *
 * @par 数据所有权
 * Id 只是 32 位下标值，不拥有任何节点；编号的含义由所属表决定。内置类型
 * TypeId 是编译期常量，不占用动态存储；其余 TypeId 由 TypeTable 按实际需要
 * 分配。index == 2^32-1 是保留的无效编号，表示“无此表项”。
 *
 * @par 与其他模块的关系
 * ExprTable、StmtTable、FuncTable、VarDeclTable、TypeTable 和 NamespaceTable
 * 的接口都以本文件的 ID 类型交换编号；Parser 通过各表工厂取得编号，求值器、
 * IRBuilder、ABI 和后端再按编号回查所属表。不同 Tag 的 Id 不能隐式互换。
 *
 * @par 设计约束
 * 每种 ID 只在其所属表实例和同一个 TranslationUnit 内有效，不同翻译单元或
 * 不同表之间不能混用。TypeId 统一表示内置类型和 TypeTable 动态类型：
 * [0, builtin_type_count) 是内置编号，之后由 TypeTable 按分配顺序编号。
 */
#pragma once

#include <cstdint>
#include <limits>

namespace ast {
/// 带标签的 32 位表项编号；默认构造为无效编号，标签只用于区分 ID 的用途。
template<class Tag>
struct Id {
    /// 保留值；任何有效表项都不会使用它。
    static constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();
    /// 表内下标；默认无效。
    std::uint32_t index = invalid;

    /// 编号是否指向某个表项。
    [[nodiscard]] constexpr bool valid() const noexcept { return index != invalid; }
    /// valid() 的反义判断。
    [[nodiscard]] constexpr bool is_invalid() const noexcept { return index == invalid; }
    constexpr bool operator==(const Id&) const noexcept = default;
};

/// 各表编号的标签类型；只用来阻止不同用途的 ID 互相赋值，不定义实体。
struct ExprTag;
struct StmtTag;
struct FunctionDeclTag;
struct TypeTag;
struct VarDeclTag;
struct NamespaceTag;
} // namespace ast

/// 指向 ExprTable、StmtTable 等对应表项的编号别名。
using ExprId = ast::Id<ast::ExprTag>;
using StmtId = ast::Id<ast::StmtTag>;
using FuncDeclId = ast::Id<ast::FunctionDeclTag>;
using TypeId = ast::Id<ast::TypeTag>;
using VarDeclId = ast::Id<ast::VarDeclTag>;
using NamespaceId = ast::Id<ast::NamespaceTag>;

namespace ast {
/**
 * @brief 内置类型枚举；枚举值即 TypeId 内置区的 index。
 *
 * 内置类型占用从 0 开始的一段 TypeId。枚举项由 builtin_type.def 按顺序生成，
 * 顺序同时决定名称表、平台布局表和 ABI 编码；新增内置类型只能追加在末尾。
 * 函数签名与变量类型仍统一保存 TypeId，不区分内置或动态来源。
 */
enum class BuiltinType : std::uint32_t {
#define BUILTIN_TYPE(Name, id, spelling, rank) Name,
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

/// 为每个内置类型生成 ast::*_type 常量；值等于 BuiltinType 枚举值。
#define BUILTIN_TYPE(Name, id, spelling, rank) \
    inline constexpr TypeId id{static_cast<std::uint32_t>(BuiltinType::Name)};
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
} // namespace ast
