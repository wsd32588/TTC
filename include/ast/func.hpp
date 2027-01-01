/**
 * @file func.hpp
 * @brief 函数声明（FunctionDecl）与函数表（FuncTable）。
 *
 * @par 数据所有权
 * FuncTable 拥有 functions_（FunctionDecl 行）和 params_（形参 VarDeclId 的扁平
 * 数组），内存来自构造时传入的 memory_resource。FunctionDecl 只保存借用的
 * string_view 名字以及 TypeId、StmtId、NamespaceId 和形参区间（offset/count）；
 * 形参声明由 VarDeclTable 拥有，函数体由 StmtTable 拥有，命名空间由
 * NamespaceTable 拥有。名字通常借用 FileTable 的源码缓冲区（预处理器合成文本
 * 需另行保证生命周期）。
 *
 * @par 与其他模块的关系
 * Parser 在函数体解析成功后调用 add_function；解析直接调用时把 FuncDeclId 存入
 * ExprTable 的 CallData；IRBuilder 读取返回类型、形参数组和函数体；ABI mangle
 * 结合 NamespaceTable 与 TypeTable 生成链接名；NamespaceId 决定函数所属命名空间。
 *
 * @par 设计约束
 * 表只追加，FuncDeclId 稳定且不复用；add_function 可能使 functions_ 和 params_
 * 扩容，已借用的指针/span 会失效。查找按 (namespace_id, name) 精确线性扫描并按
 * 声明顺序返回候选；本表不做重载决议：find 只返回首项，需要枚举全部候选时使用
 * for_each_named。当前每次 add_function 产生一条独立记录，不合并原型和定义。
 */
#pragma once

#include "ast/id.hpp"

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

/// 一条函数声明；名字借用 Token 的文本，源码和预处理器的存储需要在读取 AST 时仍然有效。
struct FunctionDecl {
    std::string_view name;      ///< 函数名；借用 Token/源码文本，必须在读取 AST 时仍有效。
    TypeId return_type;         ///< 返回类型编号（内置类型或 TypeTable 动态类型）。
    std::uint32_t param_offset; ///< 形参在 FuncTable::params_ 中的起始下标。
    std::uint32_t param_count;  ///< 形参个数；与 param_offset 一起描述 params_ 中的区间。
    StmtId body;                ///< 指向 StmtTable 中的 Compound 节点；add_function 只检查编号有效。
    NamespaceId namespace_id;   ///< 所属命名空间编号；global() 为根命名空间。
};

/**
 * @brief 一个翻译单元内的函数声明行和形参编号数组。
 *
 * @par 数据所有权
 * 拥有 functions_ 与 params_；内存来自构造时传入的 memory_resource。行只保存
 * 编号和借用的名字，不拥有形参声明、函数体或命名空间节点。
 *
 * @par 编号与失效
 * FuncDeclId 是 functions_ 下标，只在所属表内有效；追加不改变已有编号，也不复用
 * 编号。add_function 追加形参和函数行，可能使 functions_/params_ 扩容，因此
 * get()、top_level() 和 params() 返回的指针/span 在下次 add_function 之前有效；
 * 需要跨追加保存时保留 FuncDeclId。
 *
 * @par 查找与追加约定
 * 查找按 namespace_id 和 name 精确匹配，线性扫描、按声明顺序返回；函数声明可以
 * 同名同命名空间，本表不做重载决议。add_function 检查 return_type/body 有效和
 * 容量，失败返回无效 FuncDeclId，且不改变两张容器；它不验证 namespace_id、形参
 * 编号内容，也不检查 body 是否为 Compound 节点，这些由调用方保证。
 */
class FuncTable {
public:
    explicit FuncTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : functions_(resource), params_(resource) {}

    /**
     * @brief 追加一条函数声明并把形参编号复制到 params_。
     * @param name 函数名；借用调用方文本，不复制。
     * @param return_type 返回类型；必须有效。
     * @param params 形参 VarDeclId 序列；按顺序复制，必须来自表外存储。
     * @param body 函数体 StmtId；必须有效，Parser 约定指向 Compound 节点。
     * @param namespace_id 所属命名空间编号；本函数不检查其是否存在。
     * @return 新 FuncDeclId；return_type/body 无效、编号耗尽或形参区间溢出时返回
     *         无效编号且不追加。
     * @pre params 中的 VarDeclId 应属于同一 TranslationUnit 的 VarDeclTable；本函数
     *      不检查其有效性。
     * @pre params 不能是 params() 返回的 span（插入 params_ 时扩容或自引用会使该
     *      区间失效）。
     * @post 成功时 params 的副本连续追加到 params_ 末尾，函数行记录 offset/count；
     *       失败时 functions_ 与 params_ 均不变。
     * @par Algorithm 校验 return_type/body 及两表容量，计算新编号与 param_offset，
     *       插入形参编号，再追加 FunctionDecl 行。
     * @par Complexity O(params.size()) 复制，其余均摊 O(1)。
     * @warning 每个函数占一行；不验证 body 是否为 Compound、形参编号或 namespace_id
     *          是否存在，也不合并同名原型/定义。
     */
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

    /**
     * @brief 枚举同一命名空间下所有同名函数声明。
     * @param ns 目标命名空间；无效时不访问任何候选。
     * @param name 精确函数名；空字符串不匹配任何声明。
     * @param visitor 可调用对象，签名为 `(FuncDeclId, const FunctionDecl&)`；返回值被忽略。
     * @post 按 FuncDeclId 升序对每个匹配项调用一次 visitor；不修改表。
     * @par Complexity 线性 O(functions_.size())；不复制函数表。
     * @note 同名同命名空间可以有多条记录；本函数不中止，也不做重载决议，多个候选
     *       由调用方决定如何处理。
     */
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

    /**
     * @brief 返回按声明顺序首个匹配 (ns, name) 的函数声明。
     * @return 首个匹配项；没有匹配、ns 无效或 name 为空时返回无效 FuncDeclId。
     * @par Complexity 线性 O(functions_.size())。
     * @note 只返回首项，不检测重复候选；需要检查多候选时使用 for_each_named。
     */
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

    /// 返回函数声明指针；id 无效或越界返回 nullptr。指针借用 functions_，下次 add_function 前有效。
    [[nodiscard]] const FunctionDecl* get(FuncDeclId id) const noexcept {
        return id.index < functions_.size() ? &functions_[id.index] : nullptr;
    }

    /**
     * @brief 返回给定函数声明的形参编号视图。
     * @param decl 函数声明；只读取其 param_offset/param_count，按值传入。
     * @return 借用 params_ 的 span。
     * @pre decl 应来自本表（或 offset/count 描述 params_ 中的合法区间）；本重载不检查
     *      offset/count 越界，也不检查 decl 是否属于本表。
     * @warning 返回的 span 在下次 add_function 追加形参后可能失效。
     */
    [[nodiscard]] std::span<const VarDeclId> params(FunctionDecl decl) const noexcept {
        return std::span<const VarDeclId>{params_}.subspan(decl.param_offset, decl.param_count);
    }

    /// 按编号返回形参编号视图；id 无效或越界时返回空 span，其他情况同 params(FunctionDecl)。
    [[nodiscard]] std::span<const VarDeclId> params(FuncDeclId id) const noexcept {
        const FunctionDecl* fn = get(id);
        if (!fn) return {};
        return std::span<const VarDeclId>{params_}.subspan(fn->param_offset, fn->param_count);
    }

    /// 返回全部函数声明的视图（按 FuncDeclId 顺序，包含命名空间中的函数）；span 借用 functions_。
    /// 名称为 top_level，但当前不按命名空间或声明位置过滤。
    [[nodiscard]] std::span<const FunctionDecl> top_level() const noexcept {
        return functions_;
    }

private:
    std::pmr::vector<FunctionDecl> functions_; ///< 函数声明行；FuncDeclId 即下标。
    std::pmr::vector<VarDeclId> params_;       ///< 所有函数形参编号的扁平数组。
};
