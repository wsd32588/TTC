/**
 * @file expr.hpp
 * @brief 表达式 AST 节点、表达式表与直接实参区间。
 *
 * @par 数据所有权
 * ExprTable 拥有 nodes_、types_、arguments_ 与 argument_ranges_ 四个 pmr 容器，
 * 内存来自构造时传入的 memory_resource（TranslationUnit 为各表传入同一资源）。
 * Expr 只保存编号：DeclRef 引用 VarDeclTable，CallData 引用 FuncTable，实参区间
 * 引用本表的 arguments_/argument_ranges_；节点不拥有其他表的对象。联合体使 Expr
 * 保持 16 字节，实参区间外置到表中。
 *
 * @par 与其他模块的关系
 * Parser 用 ExprTable 工厂按后序追加节点并写入结果类型；求值器通过
 * Expr::first 选择顺序扫描或按边遍历，fold_expr 会原地改写节点；traverse_ast
 * 始终按边遍历；IRBuilder 和 dump_expr 通过 ExprId、type_of 与 arguments() 读取。
 *
 * @par 设计约束
 * 各工厂只追加，失败返回无效 ExprId 且不写入表；编号稳定，但追加可能使借用的
 * 指针和 span 失效。Expr::first 只描述布局，不代表表达式可以安全求值；Call 与
 * 短路 &&/|| 故意不设置 first。实参区间只保存直接实参，每个调用节点各有区间；
 * 实参个数必须由调用方按被调函数签名核对。折叠只改写节点内容，不改变编号。
 */
#pragma once

#include "ast/id.hpp"
#include "lib/integer_value.hpp"
#include "lexer/token.hpp"
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

/// 表达式节点种类；决定 Expr 联合体的活跃成员。
enum class ExprKind : std::uint8_t {
    Integer,   ///< 整型字面量或折叠结果；使用 integer_value，op 为 Invalid。
    Binary,    ///< 二元运算（含赋值）；使用 children 和 op。
    Unary,     ///< 一元运算；只使用 children.rhs 和 op。
    DeclRef,   ///< 变量引用；使用 declaration。
    Call,      ///< 直接函数调用；使用 call，实参区间另存于 ExprTable。
};

/// 表达式 AST 节点；只保存编号，不拥有所引用的变量、函数或实参节点。
struct Expr {
    /// 二元/一元运算的子节点；Unary 只使用 rhs，lhs 保持无效。
    struct Children {
        ExprId lhs; ///< 左操作数；Unary 不使用。
        ExprId rhs; ///< 右操作数（Unary 的唯一操作数）。
    };

    /// 直接调用数据：被调函数编号与实参区间索引。
    struct CallData {
        FuncDeclId callee;         ///< 被调函数声明编号，属于同一 TranslationUnit 的 FuncTable。
        std::uint32_t range_index; ///< argument_ranges_ 的下标；指向 arguments_ 中的直接实参区间。
    };

    /**
     * @brief 按 ExprKind 激活的数据；联合体保持整个 Expr 为 16 字节。
     *
     * Integer 使用 integer_value，Binary/Unary 使用 children，DeclRef 使用
     * declaration，Call 使用 call。只有 Call 需要实参区间；区间另存于 ExprTable，
     * 避免把 offset/count 扩大进每个 Expr。活跃成员由 kind 决定，其他成员不可读。
     */
    union {
        IntegerValue integer_value;
        Children children;
        VarDeclId declaration;
        CallData call;
    };
    /**
     * @brief 连续后序区间的起点；无效时必须沿子节点或实参编号遍历。
     *
     * 节点按追加顺序构造，子节点先于父节点。first 有效时，本节点子树恰好占据
     * [first.index, 本节点 index] 的连续区间，节点自身是区间末尾；消费者可以按
     * 编号升序扫描该区间（例如 fold_expr 的常量折叠）。Integer/DeclRef 的 first
     * 指向自身；Unary 仅在 rhs 是紧邻本节点之前的节点且 rhs->first 有效时有效；
     * Binary 仅在非短路运算、right->first 有效、lhs 紧邻右子树起点且 rhs 是最后
     * 节点时有效（值为 left->first，左子树自身不连续时结果仍为无效）；Call 和
     * &&/|| 节点始终无效。first 在节点创建时确定，之后追加节点不会更新它。
     * first 无效只表示这棵子树整体不满足连续后序布局（可能是 Call、短路或共享/
     * 分叉），消费者必须沿 children（Call 则沿 arguments()）遍历，不能按编号顺序
     * 扫描。
     */
    ExprId first;
    ExprKind kind; ///< 节点种类；决定联合体活跃成员。
    TokenKind op = TokenKind::Invalid; ///< Unary/Binary 的运算符；其他 kind 为 Invalid。
};

/// 左操作数已知时是否立即短路：&& 遇 0、|| 遇非 0。
constexpr bool should_short_circuit(
    TokenKind op,
    IntegerValue lhs
) noexcept {
    return (op == TokenKind::LogicalAnd && lhs == 0) ||
           (op == TokenKind::LogicalOr && lhs != 0);
}


/**
 * @brief 一个翻译单元内的表达式节点、结果类型和直接实参区间。
 *
 * @par 数据所有权
 * 拥有 nodes_、types_、arguments_、argument_ranges_；内存来自构造时传入的
 * memory_resource。types_ 与 nodes_ 一一对应，新增节点时同步追加。节点只保存
 * ExprId/VarDeclId/FuncDeclId 等编号，不拥有其他表的数据。
 *
 * @par 编号与失效
 * ExprId 是 nodes_ 下标，只在所属表内有效；追加不改变已有编号，也不复用编号。
 * 追加可能使 nodes_、types_、arguments_ 或 argument_ranges_ 扩容，所以 get()
 * 返回的指针和 arguments() 返回的 span 只在下次可能改动对应容器的追加之前有效；
 * 需要跨追加保存时保留编号。Expr::first 在节点创建时确定，后续追加不会重算。
 *
 * @par 追加失败约定
 * 工厂先检查参数、编号容量和区间溢出，失败返回无效 ExprId 且不向表追加内容；
 * 成功时返回有效编号。类型有效性由调用方和工厂分别检查：decl_ref 和 call 要求
 * 类型有效，integer/unary/binary 把传入的 type 原样写入 types_。本表不检查
 * Call 的实参与 FuncDecl 形参个数是否一致，也不检查 op 是否为合法运算符。
 */
class ExprTable {
public:
    explicit ExprTable(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : nodes_(resource), arguments_(resource), argument_ranges_(resource), types_(resource) {}

    /// 当前节点数，等于 nodes_ 与 types_ 的长度。
    [[nodiscard]] std::size_t size() const noexcept { return nodes_.size(); }

    /// 返回节点指针；id 无效或越界返回 nullptr。指针借用 nodes_，后续追加可能失效。
    [[nodiscard]] const Expr* get(ExprId id) const noexcept {
        return id.index < nodes_.size() ? &nodes_[id.index] : nullptr;
    }

    /// 返回节点的结果类型；越界返回无效 TypeId。折叠替换节点后类型保持不变。
    TypeId type_of(ExprId id) const noexcept {
        return id.index < types_.size()
            ? types_[id.index]
            : TypeId{};
    }

    /// 追加整数字面量节点；first 指向自身。type 原样保存，不检查其有效性。
    [[nodiscard]] ExprId integer(IntegerValue value, TypeId type) {
        return append(Expr{.integer_value = value, .first = next_id(), .kind = ExprKind::Integer}, type);
    }

    /// 追加变量引用节点；declaration 或 type 无效时返回无效编号，first 指向自身。
    [[nodiscard]] ExprId decl_ref(
        VarDeclId declaration,
        TypeId type
    ) {
        if (!declaration.valid() || !type.valid()) {
            return {};
        }
        return append(Expr{.declaration = declaration, .first = next_id(), .kind = ExprKind::DeclRef}, type);
    }

    /// 追加一元运算节点；仅当 rhs 是紧邻的最后一个节点且其 first 有效时设置 first。
    [[nodiscard]] ExprId unary(TokenKind op, ExprId rhs, TypeId type) {
        const Expr* right = get(rhs);
        if (!right) return {};
        const ExprId first = rhs.index + 1 == size() ? right->first : ExprId{};
        return append(Expr{.children = {{}, rhs}, .first = first, .kind = ExprKind::Unary, .op = op}, type);
    }

    /**
     * @brief 追加二元运算节点，并在布局连续时记录后序区间起点。
     * @param op 运算符；原样保存，本函数不检查它是否属于二元运算。
     * @param lhs 左操作数编号；必须已存在于本表。
     * @param rhs 右操作数编号；必须已存在于本表。
     * @param type 结果类型；原样写入 types_，不检查其有效性。
     * @return 新 Binary 节点编号；任一操作数不存在或编号耗尽时返回无效编号。
     * @pre lhs、rhs 指向本表节点；本函数不检查它们是否属于同一子树。
     * @post 成功时新节点位于 nodes_ 末尾；只有非短路且 [左子树][右子树][父节点]
     *       连续时 first 有效，否则 first 为无效编号。
     * @par Algorithm 先取左右节点，再判断 op 是否为 &&/||；非短路时检查
     *       right->first 有效、lhs 紧邻右子树起点、rhs 是最后一个节点，满足则
     *       first = left->first；最后追加节点并写入类型。
     * @par Complexity O(1)。
     * @warning first 只说明节点布局连续，不说明表达式可安全求值或无副作用；
     *          短路运算故意不设置 first，折叠时仍需按条件可达性逐边处理。
     */
    [[nodiscard]] ExprId binary(TokenKind op, ExprId lhs, ExprId rhs, TypeId type) {
        const Expr* left = get(lhs);
        const Expr* right = get(rhs);
        if (!left || !right) return {};

        // 只有 [左子树][右子树][父节点] 紧邻时，整段才可以顺序扫描。
        ExprId first;

        // 短路节点始终不设置 first：折叠/求值需按条件可达性逐边遍历，不能顺序扫描整段。
        const bool short_circuit =
            op == TokenKind::LogicalAnd ||
            op == TokenKind::LogicalOr;

        if (!short_circuit &&
            right->first.valid() &&
            lhs.index + 1 == right->first.index &&
            rhs.index + 1 == size()) {
            first = left->first;
        }
        return append(Expr{.children = {lhs, rhs}, .first = first, .kind = ExprKind::Binary, .op = op}, type);
    }

    /**
     * @brief 追加直接调用节点，并把实参区间复制到本表。
     * @param callee 被调函数声明编号；必须有效，本表不检查它是否属于 FuncTable。
     * @param arguments 直接实参编号序列；每个编号必须已存在于本表。
     * @param return_type 调用结果类型；必须有效。
     * @return 新 Call 节点编号；callee/return_type 无效、实参不存在、编号或区间
     *         容量耗尽时返回无效编号且不追加。
     * @pre arguments 必须来自表外存储（例如 Parser 的临时实参栈）；不能传入本表
     *      arguments() 返回的 span，因为插入 arguments_ 时扩容会使该区间失效。
     * @post 成功时把 arguments 按原顺序追加到 arguments_，在 argument_ranges_ 末尾
     *       记录 {offset, count}，节点 call.range_index 指向该区间；节点 first
     *       保持无效。失败时不修改任何容器。
     * @par Algorithm 校验参数与容量，检查每个实参是否存在；记录 offset/count 后
     *       复制实参，再追加区间记录和 Call 节点。
     * @par Complexity 校验与复制 O(arguments.size())，其余为均摊 O(1)。
     * @warning 实参个数与形参是否匹配由 Parser 按 FunctionDecl 校验，ExprTable
     *          不知道函数签名；嵌套调用有自己的区间，本区间只包含直接实参。
     * @see arguments
     */
    [[nodiscard]] ExprId call(
        FuncDeclId callee,
        std::span<const ExprId> arguments,
        TypeId return_type
    ) {
        constexpr auto limit = ExprId::invalid;
        if (!callee.valid() || !return_type.valid() || !next_id().valid() ||
            arguments.size() > limit - arguments_.size()) {
            return {};
        }
        for (ExprId arg : arguments) {
            if (!get(arg)) return {};
        }

        // 先收齐本次调用的直接实参。内层调用已经有自己的区间。
        const auto range = static_cast<std::uint32_t>(argument_ranges_.size());
        const auto offset = static_cast<std::uint32_t>(arguments_.size());
        const auto count = static_cast<std::uint32_t>(arguments.size());
        arguments_.insert(arguments_.end(), arguments.begin(), arguments.end());
        argument_ranges_.push_back({offset, count});
        return append(Expr{
            .call = {callee, range},
            .first = {},
            .kind = ExprKind::Call
        }, return_type);
    }

    /**
     * @brief 返回 Call 节点的直接实参区间。
     * @param id 调用节点编号。
     * @return 借用 arguments_ 的 span；id 不是有效 Call 节点时返回空 span。
     * @pre id 指向由本表 call() 构造的 Call 节点；本函数直接以 range_index 索引
     *      argument_ranges_，未做越界检查。
     * @post 不修改表；返回的 span 在下次追加调用节点（arguments_ 可能扩容）之前
     *       有效，借用到下次追加调用节点为止。
     * @par Complexity O(1)。
     * @warning 保存该 span 时不能同时继续追加调用节点；需要长期保存时复制编号。
     * @see call
     */
    [[nodiscard]] std::span<const ExprId> arguments(
        ExprId id
    ) const noexcept {
        const Expr* node = get(id);
        if (!node || node->kind != ExprKind::Call) return {};
        const auto range = argument_ranges_[node->call.range_index];
        return std::span<const ExprId>{arguments_}.subspan(range.offset, range.count);
    }

    /**
     * @brief 左操作数为常量且触发短路时，把二元节点原地改写为整数 0/1。
     * @param id 待检查的表达式编号。
     * @return 发生改写返回 true；节点无效、不是 Binary、左操作数不是 Integer 或
     *         未触发短路时返回 false，节点保持不变。
     * @pre 仅当左操作数为 Integer 且 should_short_circuit(op, lhs) 成立时改写。
     * @post 成功时节点变为 Integer，值等于 lhs != 0，first 指向自身；原 op 和
     *       children 引用被丢弃，右子树仍留在表中但其节点不再可达。
     * @par Algorithm 读取节点与左操作数，检查 kind 和短路条件，再直接覆盖节点。
     * @par Complexity O(1)。
     * @warning 原地改写会改变已有 Expr 引用观察到的内容；不追加节点，因此不会使
     *          表内指针/span 因扩容失效，但引用看到的是改写后的新语义。
     * @see replace_with_integer, fold_expr
     */
    [[nodiscard]] bool try_fold_short_circuit(ExprId id) noexcept {
        const Expr* node = get(id);
        if (!node || node->kind != ExprKind::Binary) return false;

        const Expr* lhs = get(node->children.lhs);
        if (!lhs || lhs->kind != ExprKind::Integer) return false;

        if (!should_short_circuit(node->op, lhs->integer_value)) {
            return false;
        }

        nodes_[id.index] = Expr{
            .integer_value = lhs->integer_value != 0,
            .first = id,
            .kind = ExprKind::Integer
        };

        return true;
    }

    /**
     * @brief 把已可折叠的节点原地替换为整数常量。
     * @param id 待替换节点编号；必须是本表中的节点。
     * @param value 替换后的整数值。
     * @return 替换成功返回 true；id 无效、节点是 DeclRef/Call，或 Unary/Binary 的
     *         操作数还不是 Integer 时返回 false。
     * @pre 只能自底向上归约：Unary 的 rhs、Binary 的 lhs 与 rhs 必须已经是 Integer。
     * @post 成功时节点变为 Integer，值等于 value，first 指向自身，types_ 中的结果
     *       类型不变；旧子节点仍留在表中但不再从本节点可达。失败时不修改节点。
     * @par Algorithm 先检查 kind；对 Unary/Binary 直接读取子节点编号并确认其 kind
     *       为 Integer，然后覆盖当前节点。
     * @par Complexity O(1)。
     * @warning 祖先的 first 扫描区间内可以留下旧整数，不能留下已不可达的运算：
     *          否则顺序扫描会访问这些不可达运算并可能继续折叠或报错，因此本函数
     *          要求操作数先变成 Integer。直接读取子节点下标依赖树节点编号有效。
     * @see try_fold_short_circuit, fold_expr
     */
    [[nodiscard]] bool replace_with_integer(ExprId id, IntegerValue value) noexcept {
        const Expr* node = get(id);
        if (!node) return false;
        if (node->kind == ExprKind::DeclRef ||
            node->kind == ExprKind::Call) {
            return false;
        }
        if (node->kind == ExprKind::Unary ||
            node->kind == ExprKind::Binary) {
            if (nodes_[node->children.rhs.index].kind != ExprKind::Integer) return false;
            if (node->kind == ExprKind::Binary &&
                nodes_[node->children.lhs.index].kind != ExprKind::Integer) return false;
        }
        nodes_[id.index] = Expr{.integer_value = value, .first = id, .kind = ExprKind::Integer};
        return true;
    }

private:
    /// 用当前 nodes_ 长度构造下一个编号；不改动表。
    [[nodiscard]] ExprId next_id() const noexcept {
        return ExprId{static_cast<std::uint32_t>(nodes_.size())};
    }

    /// 追加节点与对应类型；编号耗尽时返回无效编号且不写入。
    ExprId append(Expr node, TypeId type = {}) {
        const ExprId id = next_id();
        if (!id.valid()) return {};
        nodes_.push_back(node);
        types_.push_back(type);
        return id;
    }

    /// arguments_ 中一段直接实参的下标和个数。
    struct ArgumentRange {
        std::uint32_t offset; ///< 在 arguments_ 中的起始下标。
        std::uint32_t count;  ///< 实参个数。
    };

    std::pmr::vector<Expr> nodes_;              ///< 表达式节点；ExprId 即下标。
    std::pmr::vector<ExprId> arguments_;        ///< 所有调用节点直接实参的扁平编号数组。
    std::pmr::vector<ArgumentRange> argument_ranges_; ///< 每个调用节点在 arguments_ 中的区间。
    std::pmr::vector<TypeId> types_;            ///< 与 nodes_ 一一对应的结果类型。
};
