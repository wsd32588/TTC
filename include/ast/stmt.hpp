/**
 * @file stmt.hpp
 * @brief 语句 AST 节点和语句表（StmtTable）。
 *
 * @par 数据所有权
 * StmtTable 拥有 nodes_（Stmt 行）和 children_（Compound 子 StmtId 的扁平数组），
 * 内存来自构造时传入的 memory_resource。Stmt 只保存 ExprId、VarDeclId、StmtId
 * 编号，不拥有表达式、变量或子语句；这些对象由同一 TranslationUnit 的其他表
 * 持有，编号也只在对应表内有效。
 *
 * @par 与其他模块的关系
 * Parser 按语句语法调用 StmtTable 工厂，并为每个 Compound 一次性收集子语句；
 * IRBuilder 通过 get()/children() 遍历语句并查询 ExprTable/VarDeclTable；
 * FunctionDecl::body 指向本表中的 Compound 节点。Break/Continue 不保存跳转目标，
 * 由 IRBuilder 按最近一层循环解析。
 *
 * @par 设计约束
 * 表只追加，StmtId 稳定且不复用；追加可能使借用的 Stmt 指针和 children() span
 * 失效。每个 Compound 用 body.offset/count 保存 children_ 中的连续区间，只有
 * compound() 会写入 children_。联合体活跃成员由 kind 决定；工厂失败返回无效
 * StmtId，不写 nodes_（compound 也不写 children_），各次调用之间不回滚。
 */
#pragma once

#include "ast/id.hpp"

#include <limits>
#include <memory_resource>
#include <span>
#include <vector>

/// 语句种类；决定 Stmt 联合体的活跃成员。
enum class StmtKind : std::int8_t {
    Return,      ///< return 语句；expr 无效表示 void 返回。
    Expression,  ///< 表达式语句；expr 无效表示空语句。
    Compound,    ///< 复合语句；body 指向 children_ 中的区间。
    Declaration, ///< 局部声明；decl 保存变量与可选初始化器。
    If,          ///< if/else；使用 if_data。
    While,       ///< while 循环；使用 while_data。
    For,         ///< for 循环；使用 for_data。
    Do,          ///< do-while 循环；使用 while_data，先执行 body 再检查条件。
    Continue,    ///< continue 语句；无载荷，目标由 IRBuilder 解析。
    Break,       ///< break 语句；无载荷，目标由 IRBuilder 解析。
};

struct IfStmt {
    ExprId condition;    ///< 条件表达式；if_stmt 要求有效，但不检查类型或 ExprTable 归属。
    StmtId then_branch;  ///< then 分支；必须存在于 StmtTable。
    StmtId else_branch;  ///< else 分支；无效编号表示没有 else。
};

struct ForStmt {
    StmtId init;      ///< 初始化语句；无效表示省略，有效时必须存在。
    ExprId condition; ///< 条件表达式；无效表示省略，for_stmt 不校验其有效性。
    ExprId increment; ///< 步进表达式；无效表示省略，for_stmt 不校验其有效性。
    StmtId body;      ///< 循环体；必须存在于 StmtTable。
};

struct WhileStmt {
    ExprId condition; ///< 循环条件；While 和 Do 共用此结构，条件必须有效。
    StmtId body;      ///< 循环体；必须存在，Do 先执行 body 再检查 condition。
};

struct DeclStmt {
    VarDeclId declaration; ///< VarDeclTable 中的变量声明编号；工厂不检查其有效性。
    ExprId initializer;    ///< 初始化表达式；无效表示没有初始化器。
};

/// Compound 子语句在 StmtTable::children_ 中的连续区间。
struct StmtRange {
    std::uint32_t offset; ///< 在 children_ 中的起始下标。
    std::uint32_t count;  ///< 子语句个数。
};

/**
 * @brief 语句节点；联合体活跃成员由 kind 决定。
 *
 * kind 与联合体成员的对应关系：
 * - Return/Expression：expr（Return 的无效值表示 void 返回，Expression 的无效值
 *   表示空语句）；
 * - Compound：body；
 * - Declaration：decl；
 * - If：if_data；
 * - While/Do：while_data；
 * - For：for_data；
 * - Continue/Break：不携带数据；loop_jump 写入的 expr 为无效值，不应读取。
 *
 * 其余成员在对应 kind 下不活跃；所有字段都是编号或值类型，不拥有其他节点。
 */
struct Stmt {
    StmtKind kind; ///< 语句种类；决定下方联合体的活跃成员。

    // 活跃成员与 kind 的对应见上方说明；Continue/Break 不使用联合体的有效内容。
    union{
        ExprId expr;          ///< Return/Expression 的表达式编号。
        StmtRange body;       ///< Compound 的子语句区间。
        DeclStmt decl;        ///< Declaration 的变量和初始化器。
        IfStmt if_data;       ///< If 的分支数据。
        WhileStmt while_data; ///< While 和 Do 的条件及循环体。
        ForStmt for_data;     ///< For 的初始化、条件、步进和循环体。
    };
};

/**
 * @brief 一个翻译单元内的语句节点和 Compound 子语句区间。
 *
 * @par 数据所有权
 * 拥有 nodes_ 和 children_；内存来自构造时传入的 memory_resource。Stmt 只保存
 * ExprId、VarDeclId、StmtId 等编号，不拥有表达式、变量或其他语句。
 *
 * @par 编号与区间
 * StmtId 是 nodes_ 下标，只在所属表内有效；追加不改变已有编号，也不复用编号。
 * Compound 节点的 body.offset/count 指向 children_ 的连续区间，children() 据此
 * 返回 span；只有 compound() 会向 children_ 追加。get() 返回的 Stmt 指针在之后
 * 任何节点追加后可能失效，children() 返回的 span 在之后任何 compound() 追加后
 * 可能失效；需要跨追加保存时保留编号。
 *
 * @par 追加失败约定
 * 工厂先按各自的参数约束校验，再调用 append；编号耗尽时返回无效 StmtId 且不写
 * nodes_。compound 在写入前校验全部子编号以及 children_ 的 uint32 容量，失败时
 * 不写 children_ 或 nodes_。各工厂只负责自身调用，不回滚此前已经追加的节点。
 * Return/Expression 允许无效 ExprId，For 的 condition/increment 允许无效，其余
 * 引用按各工厂说明校验；本表不检查 ExprId 是否属于某个 ExprTable。
 */
class StmtTable {
public:
    explicit StmtTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : nodes_(resource), children_(resource) {}

    /// 追加 Return 语句；expr 无效表示 void 返回，不校验 ExprId 是否属于 ExprTable。
    [[nodiscard]] StmtId return_stmt(ExprId expr) {
        return append(Stmt{
            .kind = StmtKind::Return,
            .expr = expr
        });
    }
    /// 追加 Expression 语句；expr 无效表示空语句，不校验 ExprId。
    [[nodiscard]] StmtId expressions(ExprId expr) {
        return append(Stmt{
            .kind = StmtKind::Expression,
            .expr = expr,
        });
    }
    /**
     * @brief 追加 Compound 节点，并把它的一组子语句复制到 children_。
     * @param children 子语句编号序列；每个编号必须已存在于本表。
     * @return 新 Compound 的 StmtId；子编号不存在、编号或数量超出 uint32 范围时
     *         返回无效 StmtId。
     * @pre children 中每个 StmtId 都指向本表节点；children 不能是本表 children()
     *      返回的 span（插入 children_ 可能扩容并使该 span 失效或形成自引用）。
     * @post 成功时先按原顺序把子编号复制到 children_ 末尾，再追加 body={offset,
     *       count} 的 Compound 节点；失败时不改变表内容。
     * @par Algorithm 先逐个 get() 校验子编号，再检查编号容量与 offset+count 不溢出，
     *       记录 offset/count，插入子编号，最后 append 节点。
     * @par Complexity O(children.size())；追加本身均摊 O(1)。
     * @warning 只保存顺序，不检查子语句的嵌套或控制流合法性；空序列会创建一个
     *          count 为 0 的 Compound 节点。
     */
    [[nodiscard]] StmtId compound(
        std::span<const StmtId> children
    ) {
        for (StmtId id : children) {
            if (!get(id)) {
                return {};
            }
        }
        constexpr auto max = std::numeric_limits<std::uint32_t>::max();

        if (nodes_.size() >= StmtId::invalid || children_.size() > max ||
            children.size() > max - children_.size()) {
            return {};
        }

        const auto offset = static_cast<std::uint32_t>(children_.size());
        const auto count = static_cast<std::uint32_t>(children.size());

        children_.insert(children_.end(), children.begin(), children.end());

        return append(Stmt{
            .kind = StmtKind::Compound,
            .body = StmtRange{
                .offset = offset,
                .count = count,
            },
        });
    }

    /// 追加 If 节点；condition 必须有效，then_branch 必须存在，else_branch 无效表示没有 else。
    [[nodiscard]] StmtId if_stmt(
        ExprId condition,
        StmtId then_branch,
        StmtId else_branch = {}
    ) {
        if (!condition.valid() || !get(then_branch)) {
            return {};
        }

        if (else_branch.valid() && !get(else_branch)) {
            return {};
        }

        return append({
            .kind = StmtKind::If,
            .if_data = {
                .condition = condition,
                .then_branch = then_branch,
                .else_branch = else_branch
            }
        });
    }

    /// 追加 While 节点；condition 必须有效，body 必须存在。
    [[nodiscard]] StmtId while_stmt(
        ExprId condition,
        StmtId body
    ) {
        if (condition.is_invalid() || !get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::While,
            .while_data = {
                .condition = condition,
                .body = body
            }
        });
    }

    /// 追加 Do 节点；condition 必须有效，body 必须存在；与 While 共用 while_data 布局。
    [[nodiscard]] StmtId do_stmt(
        ExprId condition,
        StmtId body
    ) {
        if (condition.is_invalid() || !get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::Do,
            .while_data = {
                .condition = condition,
                .body = body
            }
        });
    }

    /// 追加 For 节点；init 有效时必须存在，body 必须存在；condition/increment 可为无效（省略）。
    [[nodiscard]] StmtId for_stmt(
        StmtId init,
        ExprId condition,
        ExprId increment,
        StmtId body
    ) noexcept{
        if (init.valid() && !get(init)) {
            return {};
        }
        if (!get(body)) {
            return {};
        }

        return append({
            .kind = StmtKind::For,
            .for_data = {
                .init = init,
                .condition = condition,
                .increment = increment,
                .body = body
            }
        });
    }

    /// 追加 Break/Continue 节点；其他 kind 返回无效 StmtId。
    /// 节点不保存跳转目标；目标由 IRBuilder 根据最近一层循环确定。
    [[nodiscard]] StmtId loop_jump(StmtKind kind) {
        if (kind != StmtKind::Break && kind != StmtKind::Continue) {
            return {};
        }
        // 目标由 IRBuilder 根据最近一层循环确定。
        return append({.kind = kind, .expr = {}});
    }

    /// 追加 Declaration 节点；不校验 VarDeclId 是否存在，initializer 无效表示没有初始化器。
    [[nodiscard]]
    StmtId declaration(
        VarDeclId id,
        ExprId initializer
    ) {
        return append(Stmt{
            .kind = StmtKind::Declaration,
            .decl{
                .declaration = id,
                .initializer = initializer
            } 
        });
    }

    /// 返回语句指针；id 无效或越界返回 nullptr。指针借用 nodes_，后续追加可能失效。
    [[nodiscard]] const Stmt* get(StmtId id) const noexcept {
        return id.index < nodes_.size() ? &nodes_[id.index] : nullptr;
    }

    /**
     * @brief 返回 Compound 节点的子语句区间。
     * @param id 语句编号。
     * @return 仅当 id 指向 Compound 且区间位于 children_ 内时返回借用 span；否则
     *         返回空 span。空 Compound 与“非 Compound/无效编号”都返回空 span，
     *         需要区分时先通过 get() 检查 kind。
     * @pre id 应为本表编号；区间 offset/count 由 compound() 写入并保持有效。
     * @post 不修改表；返回的 span 借用 children_，下次 compound() 追加后可能失效。
     * @par Complexity O(1)。
     * @warning 不检查 span 中子 StmtId 的存在性；这些编号由 compound() 创建时校验。
     */
    [[nodiscard]] std::span<const StmtId> children(
        StmtId id
    ) const noexcept {
        const Stmt* stmt = get(id);
        if (stmt == nullptr || stmt->kind != StmtKind::Compound) {
            return {};
        }

        const std::size_t offset = stmt->body.offset;
        const std::size_t count = stmt->body.count;
        if (offset > children_.size() || count > children_.size() - offset) {
            return {};
        }

        return std::span<const StmtId>{
            children_.data() + offset,
            count,
        };
    }
private:
    /// 用当前 nodes_ 长度构造编号并追加；编号耗尽时返回无效 StmtId 且不写入。
    StmtId append(Stmt node) {
        const StmtId id{
            static_cast<std::uint32_t>(nodes_.size())
        };

        if (!id.valid()) {
            return {};
        }

        nodes_.push_back(node);
        return id;
    }

    std::pmr::vector<Stmt> nodes_;      ///< 语句节点；StmtId 即下标。
    std::pmr::vector<StmtId> children_; ///< Compound 子语句的扁平编号数组。
};
