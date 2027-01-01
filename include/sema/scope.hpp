/**
 * @file scope.hpp
 * @brief 词法作用域变量绑定：保存名字到 VarDeclId 的映射，支持遮蔽与退出恢复。
 *
 * Scope 用 bindings_（所有活动绑定按加入顺序连续存放）和 marks_（每个
 * 活动作用域的起始下标）实现嵌套作用域：enter 记下当前长度，leave 截断
 * 回该长度。lookup 从后往前线性查找，返回最近（最内层）绑定的声明。
 *
 * @par 数据所有权
 * Binding::name 只是 std::string_view 借用视图，字符内存由调用方（通常是
 * Parser 当前 token/源文件或宏展开缓冲区）持有，Scope 不复制、不释放；
 * 名字必须比使用它的 Scope 活得久，且内容在绑定期间保持不变。VarDeclId
 * 是值的稳定编号，不指向 VarDecl 对象。Scope 自身拥有两个 std::vector；
 * ScopeGuard 只借用 Scope 的引用。
 *
 * @par 与其他模块的关系
 * - Parser：持有 Scope 实例；函数参数和局部变量解析后调用 bind，名字引用
 *   通过 lookup 解析为 VarDeclId 并保存到 DeclRef；ScopeGuard 在函数和
 *   复合语句解析期间自动 enter/leave。
 * - ast/id.hpp：VarDeclId 是绑定值类型。
 * - 本文件不涉及类型、求值或 IR；重复声明/遮蔽的判定由 bind 的返回值和
 *   Parser 的错误处理共同完成。
 *
 * @par 设计约束
 * - enter/leave 必须严格后进先出；默认构造的 Scope 没有 mark，在 bind 前
 *   必须先 enter（Parser 通过 ScopeGuard 保证）。leave 对空 marks_ 只有
 *   assert 保护，破坏配对是调用方错误。
 * - 同一作用域内同名重复 bind 返回 false；外层同名变量可被内层遮蔽。
 * - 只做精确、区分大小写的名字比较；没有重载、命名空间或作用域链之外的
 *   查找规则。
 * - bind/lookup 都是 O(活动绑定数) 的线性查找，当前规模下有意保持简单。
 */
#pragma once

#include "ast/id.hpp"

#include <vector>
#include <string_view>
#include <assert.h>

/// 一条活动绑定：名字与变量声明编号。名字只是借用视图。
struct Binding {
    std::string_view name;   ///< 借用的标识符拼写；不拥有字符内存。
    VarDeclId declaration;   ///< 变量声明编号；必须有效才应绑定。
};

/// 嵌套词法作用域的变量绑定表；支持 enter/leave、bind 与 lookup。
///
/// @invariant marks_ 中每个元素对应一个已进入但尚未退出的作用域，值为该
///             作用域第一条绑定的下标；marks_ 按进入顺序递增，最后一项对应
///             最内层作用域。
/// @invariant bindings_ 保存所有活动绑定的连续序列；marks_.back() 之前的
///             绑定属于外层作用域，[marks_.back(), bindings_.size()) 属于
///             当前最内层作用域。
/// @invariant bind 只在当前最内层作用域内保持名字唯一；不同作用域可同名
///             （遮蔽）。
/// @warning 构造后尚未 enter 时没有 mark：bind 会触发 assert（release 下
///          返回 false），leave 会违反前置条件；空 Scope 的 lookup 返回
///          无效 VarDeclId。
class Scope {
public:
    /// 进入新的空作用域，记录当前绑定数作为恢复点。
    /// @pre 无（可在已有作用域内嵌套调用）。
    /// @post marks_ 末尾压入 bindings_.size()；不改变已有绑定。
    void enter() {
        marks_.push_back(bindings_.size());
    }
    /// 退出当前作用域，丢弃该作用域内所有绑定并恢复外层可见性。
    /// @pre marks_ 非空，且与 enter 严格配对（LIFO）。
    /// @post bindings_.size() 恢复到最近一次 enter 前的长度；弹出该 mark。
    /// @warning 空 marks_ 时只有 assert；release 构建下行为未定义。
    void leave() {
        assert(!marks_.empty());
        bindings_.resize(marks_.back());
        marks_.pop_back();
    }

    /// 在当前最内层作用域绑定 name -> id。
    /// @param name 借用的名字视图；空名字视为无效。
    /// @param id 变量声明编号；无效编号视为无效。
    /// @return 成功 true；无 mark、空名字、无效 id 或当前作用域已有同名时
    ///         返回 false。
    /// @pre 成功时 name 指向的字符在绑定期间保持有效。
    /// @post 成功时向 bindings_ 末尾追加一项；失败时不修改任何状态。
    /// @note 只检查当前最内层作用域；外层同名绑定仍然存在，但会被新绑定
    ///       遮蔽。比较为区分大小写的精确匹配。
    /// @par Complexity O(当前作用域内绑定数)。
    [[nodiscard]] bool bind(
        std::string_view name,
        VarDeclId id
    ) {
        assert(!marks_.empty());
        if (marks_.empty() || name.empty() || !id.valid()) {
            return false;
        }

        for (std::size_t i = marks_.back();
            i < bindings_.size(); ++i) {
            if (bindings_[i].name == name) {
                return false;
            }
        }

        bindings_.push_back(Binding{.name = name, .declaration = id});
        return true;
    }

    /// 从最内层向外查找名字，返回最近绑定的 VarDeclId。
    /// @param name 待查名字；空名字返回无效编号。
    /// @return 找到返回对应 VarDeclId；未找到或空名字返回 VarDeclId{}。
    /// @pre 无；没有 mark 时仍可查询已有绑定（通常看不到任何绑定）。
    /// @post 不修改绑定表。
    /// @note 反向线性扫描 bindings_，因此内层绑定优先于外层；比较区分大小写。
    /// @par Complexity O(活动绑定数)。
    [[nodiscard]] VarDeclId lookup(
        std::string_view name
    )const noexcept {
        if (name.empty()) {
            return {};
        }

        for (auto it = bindings_.rbegin();
            it != bindings_.rend(); ++it) {
            if (it->name == name) {
                return it->declaration;
            }
        }

        return {};
    }
private:
    std::vector<Binding> bindings_;    ///< 活动绑定的连续存储；leave 通过截断删除。
    std::vector<std::size_t> marks_;   ///< 每个活动作用域的起始下标；LIFO。
};

/// RAII 作用域守卫：构造时 enter，析构时 leave；不可复制、不可移动。
///
/// 用于 Parser 的函数和复合语句解析，确保正常返回或错误提前返回时都恢复
/// 到外层作用域。析构按构造逆序执行，多个守卫自然形成 LIFO 的 enter/leave
/// 配对。
///
/// @invariant scope_ 引用的 Scope 必须比守卫活得久；构造后析构前恰好调用
///            一次 leave（由析构函数保证）。
/// @warning 禁止复制/移动，避免两个守卫析构同一作用域或漏掉 leave。
class ScopeGuard {
    public:
        /// 构造守卫并立即进入 scope 的新作用域。
        ScopeGuard(Scope& scope) : scope_(scope) {
            scope_.enter();
        }

        /// 析构时自动 leave，恢复构造前的作用域。
        ~ScopeGuard() {
            scope_.leave();
        }

        /// 守卫不可复制、不可移动，保证 enter/leave 一一配对。
        ScopeGuard(ScopeGuard&&) = delete;
        ScopeGuard& operator=(ScopeGuard&&) = delete;
        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;
private:
    Scope& scope_; ///< 不拥有 Scope；引用的作用域必须比守卫活得久。
};
