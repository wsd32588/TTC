/**
 * @file var.hpp
 * @brief 变量声明节点与 VarDeclTable（形参、局部变量和标量化字段）。
 *
 * @par 数据所有权
 * VarDeclTable 通过 IndexedVector 拥有全部 VarDecl，内存来自构造时传入的
 * memory_resource。VarDecl 只保存借用的 name string_view、TypeId、VarKind 和
 * 所属对象编号，不拥有名字文本或类型；名字通常借用 FileTable 的源码缓冲区，
 * 类型由内置 TypeId 或 TypeTable 动态 TypeId 表示。
 *
 * @par 与其他模块的关系
 * Parser 在形参、局部变量和结构体字段绑定/拆分时追加；Scope 保存对象（Parameter/
 * Local）的 VarDeclId，字段不单独进入名字查找；FuncTable::params_ 保存形参编号，
 * 表达式 DeclRef 保存变量编号；IRBuilder 和求值器通过 type 选择整数类型和槽。
 *
 * @par 设计约束
 * 表只追加，不删除也不复用编号；get() 指针在后续 add/add_fields 后可能失效。
 * Field 条目必须紧跟在所属对象之后连续存放，field() 依赖此布局；字段当前固定为
 * int 标量，没有记录偏移或内存布局。只有对象本身参与 Scope 名字查找，字段由
 * 对象编号解析；add_fields 失败时可能已经追加了部分字段。
 */
#pragma once

#include "ast/id.hpp"
#include "lib/indexed_vector.hpp"

#include <cstdint>
#include <memory_resource>
#include <span>
#include <string_view>

/// 变量声明种类；只有 Field 条目带有所属对象。
enum class VarKind : std::uint8_t {
    Parameter, ///< 函数形参。
    Local,     ///< 局部变量（含局部结构体对象本身）。
    Field,     ///< 结构体对象的标量化字段。
};

/// 一条变量或字段声明；只保存编号和借用的名字，不拥有类型或名字文本。
struct VarDecl {
    std::string_view name; ///< 变量/字段名；借用源码或预处理器文本，必须在使用期内有效。
    TypeId type;           ///< 变量类型；Field 当前固定为 ast::int_type。
    VarKind kind;          ///< 形参、局部变量或字段。
    VarDeclId object{};    ///< 只有标量化的字段才有所属对象；Parameter/Local 保持无效。
};

/**
 * @brief 一个翻译单元内的变量、形参和标量化字段声明表。
 *
 * @par 数据所有权
 * 拥有 declarations_（IndexedVector）；内存来自构造时传入的 memory_resource。
 * VarDecl 只保存编号和名字视图，不拥有 TypeTable 的类型或任何其他表的数据。
 *
 * @par 编号与失效
 * VarDeclId 是 declarations_ 下标，只在所属表内有效；追加不改变已有编号，也不
 * 复用编号。add() 和 add_fields() 可能使底层 vector 扩容，get() 返回的指针在
 * 后续追加后可能失效；需要跨追加保存时保留 VarDeclId。
 *
 * @par 追加失败约定
 * add 检查名字非空和 type 有效，失败返回无效 VarDeclId 且不追加；不检查 kind。
 * add_fields 检查 object 存在且位于表尾，逐个追加 Field；中途失败会留下已追加的
 * 部分字段并返回 false，不回滚。
 */
class VarDeclTable {
public:
    explicit VarDeclTable(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    )
        : declarations_(mr) {}

    /// 追加一条声明；name 为空或 type 无效时返回无效 VarDeclId，不追加。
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

    /// 返回声明指针；id 无效或越界返回 nullptr。指针借用 declarations_，后续追加可能失效。
    [[nodiscard]] const VarDecl* get(
        VarDeclId id
    ) const noexcept {
        return declarations_.get(id);
    }

    /**
     * @brief 紧跟在对象后面追加它的全部标量字段。
     * @param object 对象声明编号；必须是本表当前最后一项。
     * @param names 字段名序列；按列表顺序追加，名字文本借用调用方。
     * @return 成功返回 true；object 无效、object 不是最后一项或容量不足时返回 false。
     * @pre object 存在且 object.index + 1 == size()；names 中名字非空、不重复等约束
     *      由调用方保证。
     * @post 成功时每个名字变成 {name, ast::int_type, VarKind::Field, object}，紧跟
     *       object 存放，field(object, name) 可定位；对象节点本身不变。
     * @par Algorithm 校验 object 是当前最后一项后，按 names 顺序逐个追加 Field。
     * @par Complexity O(names.size())。
     * @warning 不检查字段名是否为空或重复；若中途追加失败，已追加的字段不会回滚，
     *          对象也不再位于表尾。只有对象本身参与 Scope 名字查找。
     */
    [[nodiscard]] bool add_fields(VarDeclId object, std::span<const std::string_view> names) {
        if (!get(object) || object.index + 1 != size()) return false;
        for (auto name : names) {
            if (!declarations_.append({name, ast::int_type, VarKind::Field, object}).valid())
                return false;
        }
        return true;
    }

    /**
     * @brief 在对象后面连续的字段区中按名字查找字段。
     * @param object 对象声明编号。
     * @param name 字段名。
     * @return 字段的 VarDeclId；object 无效或找不到时返回无效编号。
     * @pre object 是对象声明；它的字段已由 add_fields 连续追加在 object 之后。
     * @par Algorithm 从 object.index + 1 开始向后扫描，遇到属于其他对象的声明
     *       （var->object != object）即停止；按名字精确比较。
     * @par Complexity O(该对象的字段数)。
     */
    [[nodiscard]] VarDeclId field(VarDeclId object, std::string_view name) const noexcept {
        if (!get(object)) return {};
        for (VarDeclId id{object.index + 1}; const auto* var = get(id); ++id.index) {
            if (var->object != object) break;
            if (var->name == name) return id;
        }
        return {};
    }

    /// 当前声明总数（含对象和字段）。
    [[nodiscard]] std::size_t size() const noexcept {
        return declarations_.size();
    }
private:
    IndexedVector<VarDecl, VarDeclId> declarations_; ///< 声明存储；VarDeclId 即下标。
};
