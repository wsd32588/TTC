/**
 * @file namespace.hpp
 * @brief 命名空间声明与 NamespaceTable。
 *
 * @par 数据所有权
 * NamespaceTable 通过 IndexedVector 拥有全部 NamespaceDecl，内存来自构造时传入的
 * memory_resource。NamespaceDecl 只保存借用的 name string_view 和父 NamespaceId，
 * 不拥有名字文本；构造时创建 index 0 的全局命名空间。FuncTable 中的
 * FunctionDecl::namespace_id 引用本表节点。
 *
 * @par 与其他模块的关系
 * C++ 模式下 Parser 在 namespace 定义处调用 get_or_create 并切换当前命名空间，
 * FunctionDecl 记录 namespace_id；FuncTable::find/for_each_named 用它精确匹配；
 * ABI mangle 从函数所属命名空间沿 parent 链生成名字。全局命名空间是 {0}，没有
 * 父节点；匿名命名空间由空名字和有效 parent 表示。
 *
 * @par 设计约束
 * 表只追加、不删除，NamespaceId 稳定；get() 指针在后续 get_or_create 追加后可能
 * 失效。查找只在同一父命名空间的直接子节点中进行，线性扫描、按名字精确匹配，
 * 不解析完整路径。匿名命名空间使用空名字；根节点的 parent 无效，因此不会被
 * find(parent, "") 当作普通子节点。同一父下重复以相同名字调用 get_or_create 会
 * 复用已有节点。
 */
#pragma once

#include "ast/id.hpp"
#include "lib/indexed_vector.hpp"
#include <string_view>

/// 一条命名空间声明；全局命名空间没有父节点，其 name 为空。
struct NamespaceDecl {
    std::string_view name; ///< 命名空间名；匿名命名空间为空。
    NamespaceId parent;    ///< 父命名空间编号；全局命名空间为无效编号。

    /// 是否为全局命名空间（没有父节点）；根节点 name 也为空。
    constexpr bool is_global() const noexcept {
        return !parent.valid();
    }

    /// 是否为匿名命名空间（有父节点且名字为空）。
    constexpr bool is_anonymous() const noexcept {
        return parent.valid() && name.empty();
    }
};

/**
 * @brief 一个翻译单元的命名空间树；index 0 固定是全局命名空间。
 *
 * @par 数据所有权
 * 拥有 nodes_；内存来自构造时传入的 memory_resource。节点只保存名字视图和父
 * 编号，不拥有名字文本。
 *
 * @par 编号与失效
 * NamespaceId 是 nodes_ 下标，只在所属表内有效；追加不改变已有编号，也不复用
 * 编号。get_or_create 追加子节点可能使 nodes_ 扩容，因此 get() 返回的指针在后续
 * 追加后可能失效；名称为空时表示匿名命名空间，根节点则由 parent 无效识别。
 *
 * @par 追加失败约定
 * find 在 parent 无效时返回无效 NamespaceId；get_or_create 在 parent 无效时返回
 * 无效编号，否则复用已有节点或追加新节点，追加失败（编号耗尽）时返回无效编号。
 * 构造时创建根节点，失败结果未单独表示（根节点编号固定为 {0}）。
 */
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

    /// 返回全局命名空间编号 {0}；构造后始终存在。
    NamespaceId global() const noexcept {
        return NamespaceId{0};
    }

    /**
     * @brief 在 parent 的直接子命名空间中按名字查找。
     * @param parent 父命名空间编号；无效时返回无效编号。
     * @param name 子命名空间名字；空字符串可匹配匿名命名空间。
     * @return 首个匹配的 NamespaceId；找不到时返回无效编号。
     * @par Complexity 线性 O(nodes_.size())；不递归查找祖先或更深层。
     */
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

    /**
     * @brief 取得 parent 下的子命名空间，不存在则创建。
     * @param parent 父命名空间编号；无效时返回无效编号。
     * @param name 子命名空间名字；空字符串表示匿名命名空间。
     * @return 已有或新建的 NamespaceId；parent 无效或追加失败时返回无效编号。
     * @post 成功时若不存在则追加新节点；不修改已有节点的 name/parent；追加可能使
     *       先前 get() 返回的指针失效。
     * @par Algorithm 先校验 parent 存在，再调用 find(parent, name)，命中则复用，
     *       否则追加 {name, parent}。
     * @par Complexity O(nodes_.size()) 查找，追加均摊 O(1)。
     */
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

    /// 按编号取命名空间声明；id 无效或越界返回 nullptr。指针借用 nodes_，后续追加可能失效。
    const NamespaceDecl* get(NamespaceId id) const noexcept {
        if (!id.valid()) {
            return nullptr;
        }
        return nodes_.get(id);
    }
private:
    IndexedVector<NamespaceDecl, NamespaceId> nodes_; ///< 命名空间节点；index 0 为全局命名空间。
};
