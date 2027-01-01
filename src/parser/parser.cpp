/**
 * @file parser.cpp
 * @brief Parser 递归下降实现：token 消费、文法归约、AST 写入与错误传播。
 *
 * 本文件把 Preprocessor 提供的 PPToken 流按当前支持的产生式递归下降为
 * TranslationUnit 中的 AST。Parser 只保存 current_token_ 一个视点，不回溯；
 * 每个解析函数消费自己的产生式后把下一个 token 留给调用方。
 *
 * @par 输入、输出与状态
 * 输入是 FileTable 源文件经 Preprocessor 展开后的 PPToken 流，以及调用方
 * 提供的 TranslationUnit；输出是各 AST 表/编号和 CodeResult 错误。实现状态
 * 包括 current_token_、当前命名空间 current_namespace_、变量作用域 scope_、循环体
 * 深度 loop_depth_、调用实参栈 argument_stack_、枚举常量表 enumerators_ 以及
 * 预处理器/宏内存 arena_；AST 本身不归 Parser 所有。
 *
 * @par 模块边界
 * Lexer 只被 Preprocessor 使用，Parser 不接触原始 Token；Sema 提供整数提升、
 * 通常算术转换和 Scope/ScopeGuard 工具，Parser 不运行独立语义分析 pass；
 * Evaluator 与 IRBuilder 不参与解析，只消费 TranslationUnit 的 AST/类型表。
 *
 * @par 实际调用关系
 * @code
 * translation_unit
 *   └── declaration
 *        ├── tag_definition (C)
 *        ├── function_definition
 *        │    ├── identifier
 *        │    ├── parameter_list
 *        │    │    ├── type_specifier
 *        │    │    ├── pointer_declarator
 *        │    │    └── identifier
 *        │    └── compound_stmt
 *        │         ├── declaration_stmt
 *        │         │    ├── record_local (struct) ──> value_expr
 *        │         │    ├── type_specifier
 *        │         │    ├── identifier
 *        │         │    └── value_expr (初始化器)
 *        │         └── stmt
 *        │              ├── return_stmt ──> value_expr
 *        │              ├── if_stmt ──> value_expr, stmt, stmt?
 *        │              ├── while_stmt ──> value_expr, loop_body ──> stmt
 *        │              ├── for_stmt ──> (declaration_stmt | expression_stmt),
 *        │              │                value_expr, expr, loop_body
 *        │              ├── compound_stmt  (经 stmt 的 '{' 分支)
 *        │              ├── break/continue (仅 loop_depth_ > 0)
 *        │              └── expression_stmt ──> expr
 *        └── namespace_definition
 *             └── declaration (声明体递归)
 *
 * expr
 *   └── assignment
 *        ├── logical_or ──> logical_and ──> equality ──> relational
 *        │    └── additive ──> multiplicative ──> unary ──> postfix
 *        │         ├── primary ──> '(' expr ')'
 *        │         ├── identifier / identifier '.' identifier / 枚举常量
 *        │         └── call_expr ──> value_expr ──> assignment
 *        └── '=' value_expr ──> assignment (右递归)
 * @endcode
 *
 * 各二元层级先下降解析左操作数，再用循环吸收同层运算符，因此天然左结合；
 * assignment 和 unary 通过递归实现右结合；postfix 处理标识符、记录成员访问、
 * 枚举常量和直接调用；primary 通过 expr() 回到最低层，实现括号分组；value_expr
 * 在表达式链外检查结果不是 void。具体文法见各函数定义前的 @par Grammar。
 *
 * @par 运算符优先级与结合性（高到低）
 * primary-expression / postfix（成员访问与直接调用）
 *   > 前缀 unary（右结合）
 *   > '*' '/' '%'（左结合）
 *   > '+' '-'（左结合）
 *   > '<' '>' '<=' '>='（左结合）
 *   > '==' '!='（左结合）
 *   > '&&'（左结合）
 *   > '||'（左结合）
 *   > '='（右结合，左值仅限 DeclRef）
 * 当前没有位运算、移位、条件运算符和逗号表达式，也没有 ++/--、sizeof、强制转换、
 * 下标和指针成员访问 '->'（记录对象的一层 '.' 成员访问由 postfix 处理）。赋值
 * 右值、初始化器、实参、if/while/do/for 条件和 return 值都经 value_expr()，会
 * 拒绝 void 结果；for 的增量表达式使用 expr()。
 *
 * @par Token 与错误状态
 * advance() 覆盖 current_token_，consume() 合并“匹配并前进”。函数只在匹配
 * 当前 token 时前进；失败时可能已经消费了部分前缀和追加了部分 AST 节点，
 * 本文件不做 token/AST/NamespaceTable 回滚。CodeResult 错误由 TRY/TRY_VOID
 * 沿调用栈返回；提前 return 时依赖 ScopeGuard/NamespaceGuard 的析构恢复
 * 作用域和命名空间，call_expr 内的局部清理恢复实参栈长度；loop_body 在
 * stmt() 返回后恢复 loop_depth_。
 *
 * @par AST 表、编号与连续后序布局
 * - ExprId 来自 unit_.expressions（ExprTable）；StmtId 来自 unit_.statements；
 *   VarDeclId 来自 unit_.variables；TypeId 要么是 ast::*_type 内置编号，要么
 *   来自 unit_.types（TypeTable）；FuncDeclId 来自 unit_.functions；NamespaceId
 *   来自 unit_.namespaces。
 * - Parser 只通过各表工厂追加节点，并按后序（子节点先于父节点）构造：
 *   integer/decl_ref 的 Expr::first 指向自身；unary 仅当 rhs 是紧邻最后一个
 *   节点且其 first 有效时 first 有效；binary 仅当 lhs 的 first 有效且
 *   [lhs 子树][rhs 子树][parent] 连续时 Expr::first 有效；逻辑与/或 Binary 为
 *   短路保留 first 无效；Call 的 first 恒无效，直接实参由 ExprTable 的实参区间
 *   按源码顺序保存。first 无效时后续消费者必须沿子节点编号遍历，不能假设整段
 *   连续；Parser 不手工设置 first。
 *
 * @par 类型计算
 * primary 从字面量后缀取得结果类型；枚举常量以 ast::int_type 的 Integer 节点表示；
 * 形参/局部变量/字段的 DeclRef 使用 VarDecl::type；Call 使用 FunctionDecl::return_type。
 * unary 拒绝 void 操作数（VoidValue），! 固定为 int，其余使用 integer_promotion。
 * make_binary 只校验操作数的通常算术转换并保存结果类型（关系/相等/逻辑为 int，
 * 算术为 common）。Parser 不插入转换节点，也不保存操作数转换类型；求值器和
 * IRBuilder 依据子节点类型重新推导转换后的操作数类型。assignment 由本文件直接
 * 构造 Binary(Assign)，结果类型为左值类型，不走 make_binary；value_expr 只检查
 * 最终类型是否为 void。
 *
 * @par 作用域、命名空间与生命周期
 * Scope 绑定形参、局部变量和局部 struct 对象名；字段不绑定到 Scope，而是按
 * 对象编号经 VarDeclTable::field 查找。名字解析顺序固定为：当前 Scope 绑定
 * （支持内层遮蔽）→ 文件作用域枚举常量 enumerators_ → 当前命名空间
 * current_namespace_ 中的函数；函数名和枚举常量都不写入 Scope。名字解析及
 * 遮蔽在解析期完成并保存为 DeclRef 中的 VarDeclId。ScopeGuard 由
 * function_definition（覆盖形参与函数体）、stmt 的 '{' 分支（每个复合语句块）
 * 和 for_stmt（循环头作用域）负责进入/退出；compound_stmt 自身不进入作用域。
 * NamespaceGuard 负责 current_namespace_ 的保存与恢复。loop_depth_ 只由
 * loop_body 在循环体解析期间递增；argument_stack_ 由 call_expr 按调用层级
 * 保存/恢复直接实参。AST 名字的 string_view 通常借用 FileTable 的源缓冲区；
 * Parser::arena_ 保存预处理器宏数据/合成 token，当前不保存 AST 标识符文本。
 * enumerators_ 仅在 Parser 解析期有效，表达式中的枚举常量已经变成 Integer 节点。
 * 表扩容会使旧指针/span 失效，因此本文件只用编号跨表调用，不在追加后继续使用
 * 旧的节点指针。
 */

#include "parser/parser.hpp"
#include "ast/order.hpp"
#include "parser/parser_error.hpp"
#include "platform/type_info.hpp"
#include "sema/integer.hpp"
#include "lib/unsupported.hpp"

#include <charconv>
#include <ostream>
#include <utility>

namespace {
/**
 * @brief 临时切换 current_namespace_，析构时恢复进入前的 NamespaceId。
 *
 * namespace_definition 在解析命名空间体前构造该对象；正常返回、语法错误
 * 经 TRY_VOID 返回或提前 return 时，析构都会把 current_namespace_ 恢复为
 * 进入前的值。它只保存/恢复编号，不修改 NamespaceTable；已创建的命名空间
 * 节点不会因后续失败回滚。它不涉及 Scope 或 token。
 */
struct NamespaceGuard {
    NamespaceId& current_;
    NamespaceId previous_;

    NamespaceGuard(NamespaceId& current, NamespaceId next)
        : current_(current), previous_(current) {
        current_ = next;
    }

    ~NamespaceGuard() {
        current_ = previous_;
    }
};

/**
 * @brief 把 ExprTable 工厂返回的 ExprId 转成 CodeResult。
 *
 * ExprTable 的追加函数在编号耗尽或参数无效时返回无效 ExprId；这里统一
 * 映射为 ParserError::OutOfMemory。该函数不消费 token、不修改表。
 * @note 无效 ID 不一定真的来自内存耗尽（也可能是工厂参数无效），所以
 *       OutOfMemory 在这里是一个粗粒度的节点创建失败错误码。
 */
CodeResult<ExprId> checked_id(ExprId id) noexcept {
    if (!id.valid()) return make_error_code(ParserError::OutOfMemory);
    return CodeResult<ExprId>::Ok(id);
}

/// relational-expression 使用的比较运算符集合（不消费 token）。
constexpr bool is_relational(TokenKind op) noexcept {
    return op == TokenKind::Less ||
           op == TokenKind::Greater ||
           op == TokenKind::LessEqual ||
           op == TokenKind::GreaterEqual;
}

/// equality-expression 使用的相等运算符集合（不消费 token）。
constexpr bool is_equality(TokenKind op) noexcept {
    return op == TokenKind::Equal ||
           op == TokenKind::NotEqual;
}

/// logical-and-expression 和 logical-or-expression 共用的逻辑运算符集合（不消费 token）。
constexpr bool is_logic(TokenKind op) noexcept {
    return op == TokenKind::LogicalAnd ||
           op == TokenKind::LogicalOr;
}

/**
 * @brief 归约一个二元运算并追加 ExprTable 节点。
 * @param table 目标表达式表。
 * @param op 已经消费的二元运算符。
 * @param lhs 左操作数 ExprId。
 * @param rhs 右操作数 ExprId。
 * @return 成功返回新 Binary 节点编号；操作数无法进行通常算术转换时返回
 *         ParserError::Invalid；表追加失败由 checked_id 映射为 OutOfMemory。
 * @pre lhs 与 rhs 都是 table 中有效节点；本函数不检查 token 状态。
 * @post 成功时按后序追加一个 Binary 节点；失败时不追加该节点。
 *
 * @par Algorithm
 * 1. 读取 lhs/rhs 的结果类型，调用 sema::usual_arithmetic_conversion。
 * 2. 转换类型无效（非整数、void、指针等）时返回 Invalid。
 * 3. 关系/相等/逻辑运算的结果类型固定为 ast::int_type；其余算术运算使用 common。
 * 4. 调用 ExprTable::binary 追加节点；非短路运算仅在左右子树连续且紧邻
 *    父节点时设置 Expr::first，逻辑与/或的 first 保持无效。
 *
 * @note Parser 只负责保存结果类型，不插入显式转换节点；操作数提升/转换
 *       类型由后续 sema::operand_type 或 IR 降级根据子节点类型推导。
 * @note 逻辑与/或的左右子树都完整构造，Parser 不在这里做短路；短路判定与
 *       Expr::first 的保留由 ExprTable、求值器和 IR 降级负责。
 * @note 赋值表达式不经过本函数（assignment 直接构造 Binary(Assign)）。
 * @warning 关系/相等/逻辑结果固定为 int，但当前实现仍要求两侧能进行通常算术
 *          转换；因此只支持整数操作数，指针比较和指针逻辑运算均未实现。
 */
CodeResult<ExprId> make_binary(
    ExprTable& table,
    TokenKind op,
    ExprId lhs,
    ExprId rhs
) noexcept {
    const TypeId common = sema::usual_arithmetic_conversion(
        table.type_of(lhs),
        table.type_of(rhs)
    );

    if (common.is_invalid()) {
        return make_error_code(ParserError::Invalid);
    }

    const TypeId result =
        is_relational(op) || is_equality(op) || is_logic(op)
        ? ast::int_type
        : common;

    return checked_id(table.binary(op, lhs, rhs, result));
}
} // namespace

/**
 * @brief 解析十进制整数或括号表达式。带名字的表达式统一由 postfix 解析。
 *
 * @par Grammar
 * @code
 * primary-expression:
 *     integer-literal
 *     '(' expression ')'
 *
 * integer-literal:
 *     decimal-digit+ integer-suffix?
 * integer-suffix:
 *     'u' | 'l' | 'ul' | 'lu' | 'll' | 'ull' | 'llu'
 * @endcode
 *
 * 实际只接受十进制数字串和 decimal_literal_type() 支持的后缀（大小写不敏感，
 * 但拒绝混合大小写的 lL/Ll）；后缀必须能让数值落入某个候选类型，否则
 * decimal_literal_type() 返回无效 TypeId。前导零不按八进制解释（`010` 仍按
 * 十进制 10 解析）；词法器会把 `0x10`/`123abc` 这类文本整体扫成一个 Integer，
 * 本函数把无法解析的后缀当作 ExpectedExpression 拒绝。括号内调用 expr()，因此
 * 可包含赋值表达式；但在本层不支持十六进制/八进制/二进制整数、字符/字符串/
 * 浮点字面量、作用域限定名、成员访问或调用（标识符、记录对象的一层 '.' 成员
 * 访问和直接调用由 postfix() 处理）。
 *
 * @pre current_token_ 为 LParen 或 Integer。
 * @post 成功时消费完整 primary-expression；括号情形同时消费匹配的 ')'，但
 *       返回括号内部表达式的 ExprId，不创建 Paren 节点。
 * @return 表达式编号。括号不产生独立 AST 节点，字面量类型由后缀和数值确定；
 *         非 LParen/Integer 起点、数值溢出或后缀非法返回 ExpectedExpression，
 *         括号内缺 ')' 返回 ExpectedRParen，内部表达式错误原样传播。
 */
CodeResult<ExprId> Parser::primary() noexcept {
    if (current_token_.kind == TokenKind::LParen) {
        advance();
        const ExprId inner = TRY(expr());
        if (current_token_.kind != TokenKind::RParen) {
            return make_error_code(ParserError::ExpectedRParen);
        }
        advance();
        return CodeResult<ExprId>::Ok(inner);
    }

    if (current_token_.kind != TokenKind::Integer) {
        return make_error_code(ParserError::ExpectedExpression);
    }

    const auto text = current_token_.text;
    IntegerValue value = 0;
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value, 10);
    
    std::string_view suffix(ptr, end);
    if (ec != std::errc{}) {
        return make_error_code(ParserError::ExpectedExpression);
    }

    const TypeId type = decimal_literal_type(value, suffix);

    if (!type.valid()) {
        return make_error_code(ParserError::ExpectedExpression);
    }

    advance();
    return checked_id(unit_.expressions.integer(static_cast<std::uint64_t>(value), type));
}

/**
 * @brief 解析 unary-expression；前缀运算符右结合。
 *
 * @par Grammar
 * @code
 * unary-expression:
 *     postfix-expression
 *     '+' unary-expression
 *     '-' unary-expression
 *     '!' unary-expression
 *     '~' unary-expression
 * @endcode
 *
 * 当前只实现一元 + - ! ~；不支持前缀 ++/--、* / &（解引用/取地址）、sizeof、
 * _Alignof、强制转换，也不实现后缀 ++/--、下标和指针成员访问 '->'。记录对象的
 * 一层 '.' 成员访问和直接调用由 postfix() 处理。
 *
 * @pre current_token_ 可以开始一个 unary-expression。
 * @post 成功时消费恰好一个 unary-expression；遇到不属于本层的 token 时返回，
 *       保留给 additive 等调用方。
 * @return postfix 的结果，或新追加的 Unary 节点 ExprId；操作数为 void 时返回
 *         VoidValue，其他操作数错误原样传播。
 * @par Algorithm
 * 先读取运算符并 advance，再递归调用 unary() 构造 rhs；这保证 `-!x` 按
 * `-(!x)` 解析。随后取 rhs 的结果类型：void 操作数返回 VoidValue；`!` 固定为
 * int，其余调用 sema::integer_promotion(operand)，追加 Unary 节点。
 * @note 失败时前缀运算符已经被消费；rhs 解析失败时不会再追加父节点。
 * @warning 当前实现只检查 void：+ - ~ 对指针等非整数、非 void 操作数会得到
 *          无效 TypeId 但仍追加 Unary 节点，后续求值/IR 可能再报错；`!` 接受
 *          任意非 void 操作数（例如指针）并固定产生 int 类型。
 * @par Complexity
 * 前缀链长度为 k 时需要 O(k) 的 C++ 递归栈；没有循环消递归。
 */
CodeResult<ExprId> Parser::unary() noexcept {
    const TokenKind op = current_token_.kind;
    switch (op) {
    case TokenKind::Plus:
    case TokenKind::Minus:
    case TokenKind::Bang:
    case TokenKind::Tilde: {
        advance();
        const ExprId rhs = TRY(unary());

        const TypeId operand = unit_.expressions.type_of(rhs);
        if (operand == ast::void_type) return make_error_code(ParserError::VoidValue);

        const TypeId type = op == TokenKind::Bang
            ? ast::int_type
            : sema::integer_promotion(operand);

        return checked_id(unit_.expressions.unary(op, rhs, type));
    }
    default:
        return postfix();
    }
}

/**
 * @brief 解析 multiplicative-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * multiplicative-expression:
 *     unary-expression
 *     multiplicative-expression '*' unary-expression
 *     multiplicative-expression '/' unary-expression
 *     multiplicative-expression '%' unary-expression
 * @endcode
 *
 * '*'、'/'、'%' 左结合：`a / b / c` 解析为 `(a / b) / c`。循环每次把当前
 * lhs 和新 rhs 归约成新父节点，再作为下一轮 lhs。
 *
 * @pre current_token_ 指向 unary-expression 起点。
 * @post 成功时消费一个完整的乘法层级表达式并停在第一个不属于 * / % 的 token；
 *       该 token 留给上层（例如 additive、relational 或调用方的分号）。
 * @return 表达式 ExprId；make_binary 的统一算术转换失败时返回 Invalid。
 * @note 每轮先消费运算符再解析右操作数；右操作数失败时运算符已消费，之前的
 *       节点保留在 ExprTable 中，不会追加当前失败的 Binary 节点。
 * @par Algorithm
 * lhs = unary(); while 当前为 * / %: 记录 op，advance，rhs = unary(),
 * lhs = make_binary(table, op, lhs, rhs)。
 * @par Complexity
 * O(k) 次 token/节点操作（k 为本层运算符个数）；每轮只递归进入 unary/primary。
 */
CodeResult<ExprId> Parser::multiplicative() noexcept {
    ExprId lhs = TRY(unary());
    while (current_token_.kind == TokenKind::Star ||
           current_token_.kind == TokenKind::Slash ||
           current_token_.kind == TokenKind::Modulo) {
        const TokenKind op = current_token_.kind;
        advance();
        const ExprId rhs = TRY(unary());
        lhs = TRY(make_binary(unit_.expressions, op, lhs, rhs));
    }
    return CodeResult<ExprId>::Ok(lhs);
}

/**
 * @brief 解析 assignment-expression；右结合，赋值目标限制为 DeclRef。
 *
 * @par Grammar
 * @code
 * assignment-expression:
 *     logical-or-expression
 *     decl-ref '=' value-expression
 * decl-ref:
 *     identifier        // 解析后必须是 ExprKind::DeclRef
 * value-expression:
 *     assignment-expression
 * @endcode
 *
 * 实际实现先解析 logical_or()；若当前 token 不是 '='，直接返回左侧表达式。
 * 若存在 '='，左值必须是已经解析成 DeclRef 的表达式（括号不会产生 Paren
 * 节点，所以 `(x) = 1` 也会被接受；记录字段引用 `a.x` 也是 DeclRef，因此
 * `a.x = 1` 合法，而枚举常量、调用结果和普通算术结果不是 DeclRef），否则在
 * 消费 '=' 后返回 Invalid。右操作数经 value_expr() 解析（内部再调用
 * assignment()），因此 `a = b = 1` 右结合为 `a = (b = 1)`，且右值结果为 void
 * 时由 value_expr() 返回 VoidValue。
 * 赋值结果是 op 为 Assign 的 Binary 节点，结果类型取左值类型；不经过
 * make_binary，不做右值到左值类型的转换/兼容性检查，也没有其他左值类别。
 *
 * @pre current_token_ 指向 logical-or-expression 起点。
 * @post 成功时消费到赋值表达式末尾；没有 '=' 时原样返回 logical_or 的 ExprId。
 * @return 左侧表达式或新 Assign 节点；左值不是 DeclRef 时返回 Invalid，右值
 *         为 void 时返回 VoidValue。
 * @par Algorithm
 * lhs = logical_or(); if !consume('='): return lhs; 检查 lhs 节点为 DeclRef；
 * rhs = value_expr(); 追加 Binary(Assign, lhs, rhs, type_of(lhs))。
 * @note 失败位置：左值检查失败时 '=' 已消费，current_token_ 指向右操作数起点
 *       （或后续 token）；右值经 value_expr() 检查为 void 时表达式已消费；
 *       其他右操作数失败按右递归的失败位置返回。已追加的左侧及更早节点不回滚。
 * @warning 不检查常量/初始化状态、不可赋值类型或左右类型兼容性；例如指针
 *          形参之间的赋值可被接受。复合赋值（+= 等）没有产生式，会留给上层
 *          并以缺少 ';'、')' 等错误结束；前缀/后缀 ++/-- 同样未实现。
 */
CodeResult<ExprId> Parser::assignment() noexcept {
    const ExprId lhs = TRY(logical_or());

    if (!consume(TokenKind::Assign)) {
        return CodeResult<ExprId>::Ok(lhs);
    }

    const Expr* left = unit_.expressions.get(lhs);

    if (!left || left->kind != ExprKind::DeclRef) {
        return make_error_code(ParserError::Invalid);
    }

    const ExprId rhs = TRY(value_expr());

    return checked_id(unit_.expressions.binary(
        TokenKind::Assign,
        lhs,
        rhs,
        unit_.expressions.type_of(lhs)
    ));
}

/**
 * @brief 解析 additive-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * additive-expression:
 *     multiplicative-expression
 *     additive-expression '+' multiplicative-expression
 *     additive-expression '-' multiplicative-expression
 * @endcode
 *
 * '+'、'-' 同优先级且左结合；`a - b - c` 解析为 `(a - b) - c`。两个操作数
 * 都经过 make_binary 的通常算术转换校验，结果类型是转换后的共同类型；当前
 * 没有指针算术（指针不能通过 usual_arithmetic_conversion）。
 *
 * @pre current_token_ 指向 multiplicative-expression 起点。
 * @post 成功时消费加减链，停在第一个非 '+'/'-' 的 token；比较、相等、赋值、
 *       右括号、分号和 End 都留给调用方。
 * @return 表达式 ExprId；运算类型校验失败返回 Invalid。
 * @par Algorithm
 * lhs = multiplicative(); while 当前为 '+'/'-': 消费 op，rhs = multiplicative(),
 * lhs = make_binary(table, op, lhs, rhs)。
 * @note 右操作数失败或 make_binary 失败时，已经消费的 token 和已归约的节点
 *       不恢复；不会追加失败的那一层 Binary 节点。
 */
CodeResult<ExprId> Parser::additive() noexcept {
    ExprId lhs = TRY(multiplicative());
    while (current_token_.kind == TokenKind::Plus ||
           current_token_.kind == TokenKind::Minus) {
        const TokenKind op = current_token_.kind;
        advance();
        const ExprId rhs = TRY(multiplicative());
        
        lhs = TRY(make_binary(unit_.expressions, op, lhs, rhs));
    }
    return CodeResult<ExprId>::Ok(lhs);
}


/**
 * @brief 解析 relational-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * relational-expression:
 *     additive-expression
 *     relational-expression '<' additive-expression
 *     relational-expression '>' additive-expression
 *     relational-expression '<=' additive-expression
 *     relational-expression '>=' additive-expression
 * @endcode
 *
 * 四个关系运算符同优先级且左结合；例如 `a < b < c` 按 `(a < b) < c` 归约。
 * 关系运算结果类型固定为 ast::int_type；make_binary 仍要求两侧能进行通常
 * 算术转换，因此当前只支持整数操作数，指针比较未实现。
 *
 * @pre current_token_ 指向 additive-expression 起点。
 * @post 成功时消费加减链和所有连续关系运算，停在第一个非关系运算符 token
 *       （例如 '=='、'='、')' 或分号），留给 equality/assignment 或调用方。
 * @return 关系表达式 ExprId；操作数转换失败返回 Invalid。
 * @par Algorithm
 * lhs = additive(); while is_relational(current): 消费 op，rhs = additive(),
 * lhs = make_binary(table, op, lhs, rhs)。
 */
CodeResult<ExprId> Parser::relational() noexcept {
    ExprId lhs = TRY(additive());

    while (is_relational(current_token_.kind)) {
        const TokenKind op = current_token_.kind;
        advance();

        const ExprId rhs = TRY(additive());
        lhs = TRY(make_binary(unit_.expressions, op, lhs, rhs));
    }

    return CodeResult<ExprId>::Ok(lhs);
}

/**
 * @brief 解析 equality-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * equality-expression:
 *     relational-expression
 *     equality-expression '==' relational-expression
 *     equality-expression '!=' relational-expression
 * @endcode
 *
 * '=='、'!=' 同优先级且左结合，优先级低于关系运算、高于逻辑与运算。
 * 相等运算结果类型固定为 int，make_binary 仍要求整数操作数。
 *
 * @pre current_token_ 指向 relational-expression 起点。
 * @post 成功时消费连续相等比较，停在第一个非 '=='/'!=' token（尤其不消费 '='）。
 * @return 表达式 ExprId；操作数转换失败返回 Invalid。
 * @par Algorithm
 * lhs = relational(); while is_equality(current): 消费 op，rhs = relational(),
 * lhs = make_binary(table, op, lhs, rhs)。
 */
CodeResult<ExprId> Parser::equality() noexcept {
    ExprId lhs = TRY(relational());

    while (is_equality(current_token_.kind)) {
        const TokenKind op = current_token_.kind;
        advance();
        
        const ExprId rhs = TRY(relational());
        lhs = TRY(make_binary(unit_.expressions, op, lhs, rhs));
    }

    return CodeResult<ExprId>::Ok(lhs);
}

/**
 * @brief 解析 logical-and-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * logical-and-expression:
 *     equality-expression
 *     logical-and-expression '&&' equality-expression
 * @endcode
 *
 * '&&' 左结合，优先级低于相等运算、高于逻辑或运算。
 * 逻辑与运算结果类型固定为 int，当前仅支持整数操作数。
 *
 * @pre current_token_ 指向 equality-expression 起点。
 * @post 成功时消费连续逻辑与运算，停在第一个非 '&&' token
 *       （尤其不消费 '||' 和 '='）。
 * @return 表达式 ExprId；操作数类型无效时返回 Invalid。
 * @par Algorithm
 * lhs = equality(); while consume('&&'): rhs = equality(),
 * lhs = make_binary(table, LogicalAnd, lhs, rhs)。
 * @note 完整构建左右子树，短路语义由求值和 IR 阶段实现。
 */
CodeResult<ExprId> Parser::logical_and() noexcept {
    ExprId lhs = TRY(equality());

    while (consume(TokenKind::LogicalAnd)) {
        const ExprId rhs = TRY(equality());

        lhs = TRY(make_binary(
            unit_.expressions,
            TokenKind::LogicalAnd,
            lhs, rhs
        ));
    }

    return CodeResult<ExprId>::Ok(lhs);
}

/**
 * @brief 解析 logical-or-expression，使用循环消除直接左递归。
 *
 * @par Grammar
 * @code
 * logical-or-expression:
 *     logical-and-expression
 *     logical-or-expression '||' logical-and-expression
 * @endcode
 *
 * '||' 左结合，优先级低于逻辑与运算、高于赋值运算。
 * 逻辑或运算结果类型固定为 int，当前仅支持整数操作数。
 *
 * @pre current_token_ 指向 logical-and-expression 起点。
 * @post 成功时消费连续逻辑或运算，停在第一个非 '||' token
 *       （尤其不消费 '='）。
 * @return 表达式 ExprId；操作数类型无效时返回 Invalid。
 * @par Algorithm
 * lhs = logical_and(); while consume('||'): rhs = logical_and(),
 * lhs = make_binary(table, LogicalOr, lhs, rhs)。
 * @note 完整构建左右子树，短路语义由求值和 IR 阶段实现。
 */
CodeResult<ExprId> Parser::logical_or() noexcept {
    ExprId lhs = TRY(logical_and());

    while (consume(TokenKind::LogicalOr)) {
        const ExprId rhs = TRY(logical_and());

        lhs = TRY(make_binary(
            unit_.expressions,
            TokenKind::LogicalOr,
            lhs, rhs
        ));
    }

    return CodeResult<ExprId>::Ok(lhs);
}

/**
 * @brief 解析 assignment-expression 并要求结果不是 void。
 *
 * @par Grammar
 * @code
 * value-expression:
 *     assignment-expression    // 结果类型不得为 void
 * @endcode
 *
 * 用于需要表达式值的位置：赋值右值、局部变量/字段初始化器、函数实参、
 * if/while/do/for 条件和非 void 函数的 return 值。表达式语句和 for 的增量
 * 表达式使用 expr()，不经过本函数，因此 void 调用可以作为语句或增量出现。
 * 括号本身不检查 void，但外层值上下文在拿到最终类型后仍会拒绝。
 *
 * @pre current_token_ 指向表达式起点。
 * @post 成功时消费完整 assignment-expression；因结果为 void 失败时表达式也已
 *       消费，current_token_ 停在表达式后的第一个 token。
 * @return 非 void 表达式的 ExprId；结果为 void 时返回 VoidValue。
 * @note 只比较 TypeId 是否为 ast::void_type，不检查其他类型兼容性。
 */
CodeResult<ExprId> Parser::value_expr() noexcept {
    const ExprId id = TRY(assignment());
    if (unit_.expressions.type_of(id) == ast::void_type) {
        return make_error_code(ParserError::VoidValue);
    }
    return CodeResult<ExprId>::Ok(id);
}

/**
 * @brief 解析直接调用的实参列表并追加 Call 节点。
 *
 * @par Grammar
 * @code
 * call-expression:
 *     '(' ')'
 *     '(' value-expression ( ',' value-expression )* ')'
 * @endcode
 *
 * 函数名和它的查找已由 postfix() 完成；本函数从 '(' 开始。实参必须是
 * value_expr()（void 实参返回 VoidValue），不允许尾随逗号；空实参表只在
 * fn.param_count == 0 时通过。实参数量与 FunctionDecl::param_count 不一致时
 * 返回 ArgumentCountMismatch。通过后调用 ExprTable::call 追加 Call，结果类型为
 * 被调函数的返回类型；直接实参由 ExprTable 的实参区间保存，Call 的 Expr::first 无效。
 *
 * @pre callee 是 functions 表中的有效 FuncDeclId；当前 token 为 '('，否则返回
 *      ExpectedLParen 且不消费。
 * @post 成功时消费到匹配 ')' 之后，current_token_ 指向调用后的第一个 token；
 *       argument_stack_ 恢复到进入本层时的长度（嵌套调用的内层自行恢复）。
 * @return Call 节点的 ExprId；缺少 ')'、实参非法、实参个数不匹配或表追加失败
 *         时返回错误。缺少 ')' 时 current_token_ 停在非 ')' token；实参个数不匹配
 *         时 current_token_ 停在尚未消费的 ')'；表追加失败（OutOfMemory）时已消费 ')'。
 * @par Algorithm
 * 1. 消费 '('；若紧随 ')' 则按空实参表继续。
 * 2. 用 ArgumentScope 记录 argument_stack_ 当前长度；循环调用 value_expr() 并把
 *    实参压栈，消费逗号继续，直到没有逗号。
 * 3. 此时必须为 ')'；比较本层实参数与 fn.param_count，成功则消费 ')' 并调用
 *    ExprTable::call(callee, args, fn.return_type)。
 * @note 实参先收集在 Parser::argument_stack_，最终由 ExprTable::call 复制到
 *       ExprTable 的实参区间；内层调用返回时 ArgumentScope 会把栈缩回本层基准，
 *       因此外层的直接实参不会被内层调用破坏。`f(1,)` 会在第二个实参处报
 *       ExpectedExpression；`f(1 2)` 报 ExpectedRParen。
 * @warning 只支持已登记的直接函数名调用：不支持函数指针、通过括号或表达式调用、
 *          重载决议、默认实参和可变参数；被调函数必须在调用点之前定义（无原型），
 *          当前函数体解析时自身尚未登记，因此不支持递归。
 */
CodeResult<ExprId> Parser::call_expr(FuncDeclId callee) noexcept {
    if (!consume(TokenKind::LParen)) return make_error_code(ParserError::ExpectedLParen);

    // 递归期间只保存下标。内层返回时（包括 TRY 提前返回）恢复外层的实参。
    struct ArgumentScope {
        std::vector<ExprId>& stack;
        std::size_t base = stack.size();
        ~ArgumentScope() { stack.resize(base); }
    } scope{argument_stack_};

    if (current_token_.kind != TokenKind::RParen) {
        do {
            const ExprId arg = TRY(value_expr());
            argument_stack_.push_back(arg);
        } while (consume(TokenKind::Comma));
    }
    if (current_token_.kind != TokenKind::RParen) {
        return make_error_code(ParserError::ExpectedRParen);
    }

    const auto args = std::span<const ExprId>{argument_stack_}.subspan(scope.base);
    const auto& fn = *unit_.functions.get(callee);
    if (args.size() != fn.param_count) {
        return make_error_code(ParserError::ArgumentCountMismatch);
    }
    advance();
    return checked_id(unit_.expressions.call(callee, args, fn.return_type));
}

/**
 * @brief 解析标识符引用、记录成员访问、枚举常量或直接函数调用。
 *
 * @par Grammar
 * @code
 * postfix-expression:
 *     primary-expression
 *     identifier
 *     identifier '.' identifier
 *     function-name call-expression
 * call-expression:
 *     '(' ')'
 *     '(' value-expression ( ',' value-expression )* ')'
 * @endcode
 *
 * 非 Identifier 起点直接交给 primary()。Identifier 的解析顺序固定为：
 * 1. 当前 Scope 中的形参/局部变量/局部 struct 对象（内层可遮蔽外层）。若变量
 *    类型是 TypeKind::Record，必须紧跟 '.' 并查找字段，只支持一层成员访问；
 *    得到的字段引用也是 DeclRef。记录对象不能单独作为值使用。
 * 2. Parser::enumerators_ 中文件作用域的枚举常量，产生 ast::int_type 的
 *    Integer 节点（与枚举对象的整数类型无关）。
 * 3. 当前命名空间 current_namespace_ 中名字精确匹配的函数（只查本层，不查
 *    外层命名空间）；必须恰好有一个候选且紧跟 '('，由 call_expr() 完成调用。
 *    多个候选返回 OverloadUnsupported，候选不按声明顺序选择。
 *
 * @pre current_token_ 指向表达式原子起点（Identifier、Integer 或 '('）。
 * @post 成功时消费恰好一个 postfix-expression；当前 token 留给上层运算符或
 *       分隔符。失败时已消费的前缀（名字、'.'、字段名、调用实参等）不回滚。
 * @return 变量/字段/枚举常量的 ExprId 或直接调用的 Call ExprId；失败时返回
 *         NotCallable、ExpectedMemberAccess、UnknownMember、UndeclaredIdentifier、
 *         OverloadUnsupported 或 call_expr()/primary() 的错误。
 * @note 名字解析在解析期完成：变量和字段引用保存 VarDeclId，函数调用保存
 *       FuncDeclId；字段引用是 DeclRef，因此可以作为赋值左值。标量变量、字段或
 *       枚举常量后跟 '(' 时在消费 '(' 前返回 NotCallable；记录对象未跟 '.' 时
 *       返回 ExpectedMemberAccess。未知名字和重名函数在消费名字之前返回错误，
 *       current_token_ 仍指向该 Identifier；成员查找失败时字段名已被消费。
 *       函数名后不是 '(' 时由 call_expr() 报 ExpectedLParen。
 * @warning 不支持后缀 ++/--、下标、指针成员访问 '->'、多层成员 a.x.y、通过
 *          括号或表达式调用函数、函数指针、递归和先调用后定义（函数体解析完成
 *          后才登记 FuncDecl）；也不支持命名空间限定名。记录类型对象只能来自
 *          局部 struct 声明（record_local），参数和全局对象都不能声明为 struct。
 */
CodeResult<ExprId> Parser::postfix() noexcept {
    if (current_token_.kind != TokenKind::Identifier) return primary();

    const auto name = current_token_.text;
    VarDeclId var_id = scope_.lookup(name);
    if (var_id.valid()) {
        advance();
        const VarDecl* var = unit_.variables.get(var_id);
        const Type* type = unit_.types.get(var->type);
        if (type && type->kind == TypeKind::Record) {
            if (!consume(TokenKind::Dot)) return make_error_code(ParserError::ExpectedMemberAccess);
            var_id = unit_.variables.field(var_id, TRY(identifier()));
            if (!var_id.valid()) return make_error_code(ParserError::UnknownMember);
            var = unit_.variables.get(var_id);
        }
        if (current_token_.kind == TokenKind::LParen) return make_error_code(ParserError::NotCallable);
        return checked_id(unit_.expressions.decl_ref(var_id, var->type));
    }
    if (const auto* item = enumerator(name)) {
        advance();
        if (current_token_.kind == TokenKind::LParen) return make_error_code(ParserError::NotCallable);
        return checked_id(unit_.expressions.integer(
            static_cast<IntegerValue>(item->value), ast::int_type));
    }

    // 暂不做重载决议。不能因声明顺序不同而静默绑定第一个候选。
    FuncDeclId callee;
    bool multiple = false;
    unit_.functions.for_each_named(current_namespace_, name,
        [&](FuncDeclId id, const FunctionDecl&) {
            if (callee.valid()) multiple = true;
            callee = id;
        });
    if (!callee.valid()) return make_error_code(ParserError::UndeclaredIdentifier);
    if (multiple) return make_error_code(ParserError::OverloadUnsupported);
    advance();
    return call_expr(callee);
}

/**
 * @brief 解析 identifier 并返回其源码文本视图。
 *
 * @par Grammar
 * @code
 * identifier:
 *     Identifier
 * @endcode
 *
 * @pre current_token_ 为 Identifier。
 * @post 成功时消费该 Identifier，current_token_ 指向下一个 token；返回的
 *       string_view 借用当前 token 的 text（通常来自 FileTable 源码缓冲区）。
 * @return 成功返回名字视图；否则返回 ExpectedIdentifier，且不消费 token。
 * @note 这里不查作用域、不检查保留名；声明名与参数名由调用方决定绑定语义。
 *       表达式中的标识符由 postfix() 按 Scope → 枚举常量 → 当前命名空间函数解析，
 *       不走这个辅助函数。
 * @warning 返回的视图与 token 文本共享生命周期：必须保证 FileTable（以及未来
 *          可能合成名字的 Arena）在存储该名字的 AST 被读取前仍然存活。
 */
CodeResult<std::string_view> Parser::identifier() noexcept {
    if (current_token_.kind != TokenKind::Identifier) {
        return make_error_code(ParserError::ExpectedIdentifier);
    }
    const auto name = current_token_.text;
    advance();
    return CodeResult<std::string_view>::Ok(name);
}

/**
 * @brief 解析受支持的基本类型关键字。
 *
 * @par Grammar
 * @code
 * type-specifier:
 *     'int' | 'void' | 'char' | 'float' | 'double'
 * @endcode
 *
 * 分支由 def/type_keyword.def 宏展开生成；成功消费一个关键字并返回对应
 * ast::*_type 内置 TypeId。当前不支持 signed/unsigned、short/long、struct/
 * union/enum、bool、typedef 名、const/volatile、static/inline，也不支持未知
 * 类型名；struct/enum 由 tag_definition/declaration_stmt/record_local 单独处理，
 * 不经过本函数。
 *
 * @pre current_token_ 指向类型起点。
 * @post 成功时消费类型关键字；失败时 current_token_ 不变并返回 ExpectedInt。
 * @return 内置 TypeId；没有匹配时返回 ExpectedInt（其错误文本为 expected 'int'，
 *         即使本函数也会接受 void/char/float/double）。
 * @note 当前调用点：parameter_list 可到达全部五个分支；declaration_stmt 只在
 *       KwInt 分支调用它（因此局部变量只支持 int）；function_definition 自己
 *       消费 int/void，不调用本函数；struct/enum 标签声明在 tag_definition 和
 *       declaration_stmt 中单独分派。
 */
CodeResult<TypeId> Parser::type_specifier() {
    switch (current_token_.kind) {
#define TYPE_KEYWORD(name, str, id) \
    case TokenKind::name:{          \
        advance();                  \
        return CodeResult<TypeId>::Ok(ast::id); \
    }
#include "def/type_keyword.def"
#undef TYPE_KEYWORD
        default:
            return make_error_code(ParserError::ExpectedInt);
    }
}

/**
 * @brief 在既有类型上解析零个或多个前缀 '*'，构造指针类型。
 *
 * @par Grammar
 * @code
 * pointer-declarator:
 *     { '*' }
 * @endcode
 *
 * @param base 已解析的基类型（通常来自 type_specifier）。
 * @pre base 是有效 TypeId；当前调用点是 parameter_list。
 * @post 每消费一个 '*' 就令 base = unit_.types.pointer_to(base)，最终返回
 *       最外层指针类型；current_token_ 指向第一个非 '*' token。
 * @return 成功返回指针（或原 base）TypeId；TypeTable::pointer_to 返回无效时
 *         返回 Invalid。
 * @par Algorithm
 * 循环 consume(Star)；每次通过 TypeTable 去重/创建 Pointer 类型（编号从
 * ast::builtin_type_count 之后分配）。没有 '*' 时直接返回 base。
 * @note TypeTable 追加发生在消费 '*' 之后，因此失败路径可能已经消耗部分
 *       '*' 并新增了 TypeTable 项。当前只支持 `*` 前缀，不支持 const/volatile、
 *       数组声明符、函数指针/指针函数括号、可变参数或名字绑定。当前只有
 *       parameter_list 使用本函数；局部声明和函数返回类型都不解析指针，因此
 *       不存在局部指针变量或返回指针的函数（形参可写成 `int *p` / `void *p`）。
 * @par Complexity
 * 每个 '*' 一次 TypeTable::pointer_to 线性查找，O(k * 已存类型数)；
 * 当前类型表很小。
 */
CodeResult<TypeId> Parser::pointer_declarator(TypeId base) {
    while (consume(TokenKind::Star)) {
        base = unit_.types.pointer_to(base);

        if (!base.valid()) {
            return make_error_code(ParserError::Invalid);
        }
    }

    return CodeResult<TypeId>::Ok(base);
}

/**
 * @brief 解析 if 语句，else 与最近未匹配的 if 结合。
 *
 * @par Grammar
 * @code
 * if-statement:
 *     'if' '(' value-expression ')' statement ( 'else' statement )?
 * @endcode
 *
 * @pre current_token_ 为 KwIf；否则返回 std::errc::invalid_argument 且不消费 token。
 * @post 成功时消费 if 条件、then 分支以及可选的 else 分支；current_token_ 指向
 *       下一条语句首 token。没有 else 时 StmtTable 中 else 分支为无效 StmtId。
 * @return if 语句的 StmtId；条件/分支/表追加失败时返回错误。
 * @par Algorithm
 * 消费 'if'、'('、调用 value_expr() 解析条件表达式、消费 ')'，再调用
 * stmt(return_type) 解析 then；随后若当前为 KwElse 则消费它并解析 else 分支，
 * 最后追加 StmtKind::If。then 分支中的 stmt() 会递归先消费其内部的 else，
 * 因此无需额外 lookahead 即可实现 dangling-else 的最近匹配规则。
 * @note if_stmt 本身不进入 Scope；分支中的复合语句由 stmt() 的 '{' 分支创建
 *       ScopeGuard。return_type 只用于让分支内的 return 继承当前函数类型。
 * @warning 条件经 value_expr() 解析，void 结果返回 VoidValue；不要求是标量/
 *          布尔类型（例如指针可以作为条件），解析器只保证它是完整表达式。
 *          单条声明（如 `if (x) int y;`）不是 statement，必须写复合语句；
 *          多个 if/else 嵌套只由递归和当前 token 决定，没有回溯。
 */
CodeResult<StmtId> Parser::if_stmt(
    TypeId return_type
) noexcept {
    if (!consume(TokenKind::KwIf)) {
        return make_error_code(std::errc::invalid_argument);
    }

    if (!consume(TokenKind::LParen)) {
        return make_error_code(ParserError::ExpectedLParen);
    }

    const ExprId condition = TRY(value_expr());

    if (!consume(TokenKind::RParen)) {
        return make_error_code(ParserError::ExpectedRParen);
    }
    const StmtId then_branch = TRY(stmt(return_type));

    StmtId else_branch{};
    if (consume(TokenKind::KwElse)) {
        else_branch = TRY(stmt(return_type));
    }

    const StmtId res = unit_.statements.if_stmt(
        condition,
        then_branch,
        else_branch
    );

    if (!res.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(res);
}

/**
 * @brief 在递增 loop_depth_ 的状态下解析循环体语句。
 *
 * @pre current_token_ 指向循环体语句起点。
 * @post 无论成功还是错误，返回后 loop_depth_ 恢复为进入前的值；不进入新的 Scope。
 * @return stmt() 的 StmtId 或错误，原样返回。
 * @note 只有循环体经本函数解析时 stmt() 才接受 break/continue；循环条件和
 *       for 的初始化/增量都不在这个计数内解析。
 */
CodeResult<StmtId> Parser::loop_body(TypeId return_type) noexcept {
    ++loop_depth_;
    auto result = stmt(return_type);
    --loop_depth_;
    return result;
}

/**
 * @brief 解析 while 与 do...while 语句。
 *
 * @par Grammar
 * @code
 * while-statement:
 *     'while' '(' value-expression ')' statement
 * do-while-statement:
 *     'do' statement 'while' '(' value-expression ')' ';'
 * @endcode
 *
 * 两个条件都经 value_expr()，void 结果返回 VoidValue；do...while 的循环体在
 * 'while' 之前解析，末尾必须有 ';'。循环体统一经 loop_body() 解析，因此
 * break/continue 只在循环体内合法。
 *
 * @pre current_token_ 为 KwWhile 或 KwDo；否则返回 std::errc::invalid_argument 且不消费 token。
 * @post 成功时消费整条循环语句（do...while 包含末尾分号）；current_token_ 指向
 *       下一条语句首 token。
 * @return while 语句返回 StmtKind::While 节点，do...while 返回 StmtKind::Do 节点；
 *         条件、循环体、关键字或表追加失败时返回错误（缺少 while、'('、')'、';'
 *         分别返回 ExpectedWhile、ExpectedLParen、ExpectedRParen、ExpectedSemicolon）。
 * @par Algorithm
 * 当前为 'do' 时先消费它并解析循环体；随后要求并消费 'while'、'('、条件
 * value_expr()、')'；do...while 要求 ';'，while 再调用 loop_body() 解析循环体。
 * 最后按 is_do 追加 Do 或 While 节点。
 * @note while_stmt 本身不进入 Scope；循环体中的复合语句由 stmt() 的 '{' 分支创建
 *       ScopeGuard。return_type 只用于让循环体内的 return 继承当前函数类型。
 *       循环体经 loop_body()，所以 break/continue 合法；条件在 loop_body() 之外
 *       解析，不增加 loop_depth_。
 */
CodeResult<StmtId> Parser::while_stmt(
    TypeId return_type
) noexcept {
    if (current_token_.kind != TokenKind::KwWhile &&
        current_token_.kind != TokenKind::KwDo) {
        return make_error_code(std::errc::invalid_argument);
    }

    const bool is_do = consume(TokenKind::KwDo);
    StmtId body{};

    if (is_do) {
        body = TRY(loop_body(return_type));
    }
    if (!consume(TokenKind::KwWhile))
        return make_error_code(ParserError::ExpectedWhile);

    if (!consume(TokenKind::LParen))
        return make_error_code(ParserError::ExpectedLParen);

    const ExprId condition = TRY(value_expr());

    if (!consume(TokenKind::RParen))
        return make_error_code(ParserError::ExpectedRParen);

    if (is_do) {
        if (!consume(TokenKind::Semicolon))
            return make_error_code(ParserError::ExpectedSemicolon);
    } else {
        body = TRY(loop_body(return_type));
    }

    const StmtId res =
        is_do
        ? unit_.statements.do_stmt(condition, body)
        : unit_.statements.while_stmt(condition, body);

    if (res.is_invalid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(res);
}

/**
 * @brief 解析 for 语句；循环头有独立作用域，条件/增量可省略。
 *
 * @par Grammar
 * @code
 * for-statement:
 *     'for' '(' for-init for-condition? ';' for-increment? ')' statement
 * for-init:
 *     declaration-statement    // 自带第一个 ';'
 *     expression-statement     // 空 init 也生成空表达式语句
 * for-condition:
 *     value-expression
 * for-increment:
 *     expression
 * @endcode
 *
 * init 总是调用 declaration_stmt() 或 expression_stmt()，二者各自消费第一个
 * ';'；空 init（如 `for (;;)`）也会生成一个 ExprId 无效的空 Expression 语句。
 * 空条件与空增量分别用无效 ExprId 表示，不为它们创建表达式节点。条件经
 * value_expr() 拒绝 void；增量经 expr()，因此 void 调用可以作为增量出现。
 *
 * @pre current_token_ 为 KwFor；否则返回 ExpectedFor 且不消费 token。
 * @post 成功时消费 'for'、'('、init（含第一个 ';'）、可选条件与第二个 ';'、可选
 *       增量、')' 和循环体；current_token_ 指向循环后的第一个 token，返回
 *       StmtKind::For 节点。
 * @return For 语句的 StmtId；init 的错误、缺少 ';'/')'、条件/循环体错误或表追加
 *         失败时返回对应错误。
 * @par Algorithm
 * 1. 消费 'for' 和 '('，构造 ScopeGuard 为循环头建立作用域。
 * 2. 当前为 int/enum/struct 时用 declaration_stmt() 解析 init，否则用
 *    expression_stmt()；两者都消费紧随其后的 ';'。
 * 3. 条件为空则消费 ';'，否则 value_expr() 后要求 ';'；增量为空则消费 ')'，
 *    否则 expr() 后要求 ')'。
 * 4. 用 loop_body() 解析循环体，最后追加 For 节点。
 * @note init 中声明的局部变量/局部 struct 对象在循环头作用域内对条件、增量和
 *       循环体可见，循环结束后由 ScopeGuard 恢复；循环体若为花括号块，stmt() 的
 *       '{' 分支还会再建一层内层作用域。return_type 传给循环体中的 return。
 * @warning 循环体必须是 statement，不能直接写 `for (...) int x;`；init 中的声明
 *          只支持 int/enum/struct（不支持局部指针等）。条件走 value_expr() 而
 *          增量走 expr()，两者对 void 的处理不一致。缺少 init 分号、条件分号或
 *          增量右括号时分别返回 ExpectedSemicolon、ExpectedSemicolon 或
 *          ExpectedRParen；循环头分号不会由外层补上。
 */
CodeResult<StmtId> Parser::for_stmt(
    TypeId return_type
) noexcept {
    if (!consume(TokenKind::KwFor)) {
        return make_error_code(ParserError::ExpectedFor);
    }

    if (!consume(TokenKind::LParen)) {
        return make_error_code(ParserError::ExpectedLParen);
    }

    ScopeGuard guard(scope_);

    StmtId init;
    if (current_token_.kind == TokenKind::KwInt ||
        current_token_.kind == TokenKind::KwEnum ||
        current_token_.kind == TokenKind::KwStruct) {
        init = TRY(declaration_stmt());
    } else {
        init = TRY(expression_stmt());
    }

    ExprId condition;
    if (current_token_.kind == TokenKind::Semicolon) {
        advance();
    } else {
        condition = TRY(value_expr());
        if (!consume(TokenKind::Semicolon)) {
            return make_error_code(ParserError::ExpectedSemicolon);
        }
    }

    ExprId increment;
    if (current_token_.kind == TokenKind::RParen) {
        advance();
    } else {
        increment = TRY(expr());
        if (!consume(TokenKind::RParen)) {
            return make_error_code(ParserError::ExpectedRParen);
        }
    }
    
    StmtId body = TRY(loop_body(return_type));
    if (body.is_invalid()) {
        return make_error_code(ParserError::Invalid);
    }

    const StmtId res = unit_.statements.for_stmt(
        init, condition, increment, body
    );
    if (res.is_invalid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<StmtId>::Ok(res);
}

/**
 * @brief 解析形参表并绑定形参变量；() 与 (void) 都产生空形参表。
 *
 * @par Grammar
 * @code
 * parameter-list:
 *     '(' ')'
 *     '(' 'void' ')'
 *     '(' parameter-declaration ( ',' parameter-declaration )* ')'
 * parameter-declaration:
 *     type-specifier pointer-declarator? identifier
 * @endcode
 *
 * @pre current_token_ 为 '('，且调用方已经进入函数作用域（有 Scope mark）。
 * @post 成功时消费到匹配 ')' 之后；每个形参按出现顺序追加 VarDecl(Parameter)，
 *       绑定到当前 Scope，并作为 VarDeclId 列表返回。
 * @return 形参编号列表；缺少 ')'、类型/名字错误、void 出现在已有形参之后
 *         （Invalid）、重复参数（DuplicateParameter）或表追加失败时返回错误。
 * @par Algorithm
 * 先消费 '('；若立即看到 ')' 返回空表。否则循环解析 type-specifier、
 * pointer-declarator、决定是否为空表的 void 或 identifier；把每个参数追加到
 * VarDeclTable 并 Scope::bind，随后消费逗号继续。循环结束后消费 ')'。
 * @note `(void)` 是循环中的特殊空表分支：只有在已解析参数列表为空时遇到
 *       void 才允许 break；`(int x, void)` 会返回 Invalid，`(void, int)` 会
 *       在期望 ')' 时因逗号返回 ExpectedRParen。空表判断看 pointer_declarator
 *       之后的类型，所以 `void *p` 是普通的 void 指针形参，不触发空表分支。
 * @note 形参名必填，不支持无名参数、默认实参、`...` 可变参数、数组/函数
 *       声明符或限定符；type_specifier 能识别 char/float/double，但当前函数
 *       返回类型仍只允许 int/void。形参和局部变量可遮蔽文件作用域的枚举常量
 *       与函数名（函数名和枚举常量都不写入 Scope）。
 * @warning 先追加 VarDecl 再 bind；重复形参在 bind 失败时返回 DuplicateParameter，
 *          但已追加的 VarDecl 不回滚，已绑定的前面形参会在函数 ScopeGuard 退出时
 *          随 Scope 恢复，AST/表本身不会回滚。
 */
CodeResult<std::vector<VarDeclId>> Parser::parameter_list() noexcept {
    if (!consume(TokenKind::LParen)) {
        return make_error_code(ParserError::ExpectedLParen);
    }

    if (consume(TokenKind::RParen)) {
        return CodeResult<std::vector<VarDeclId>>::Ok({});
    }

    std::vector<VarDeclId> params;

    do {
        const TypeId base = TRY(type_specifier());
        const TypeId type = TRY(pointer_declarator(base));
        if (type == ast::void_type) {
        if (!params.empty()) {
                return make_error_code(ParserError::Invalid);
            }
            break;
        }
        const auto name = TRY(identifier());

        const VarDeclId id = unit_.variables.add(
            name, type, VarKind::Parameter
        );

        if (!id.valid()) {
            return make_error_code(ParserError::Invalid);
        }
        if (!scope_.bind(name, id)) {
            return make_error_code(ParserError::DuplicateParameter);
        }
        params.push_back(id);
    } while (consume(TokenKind::Comma));

    if (!consume(TokenKind::RParen)) {
        return make_error_code(ParserError::ExpectedRParen);
    }
    return CodeResult<std::vector<VarDeclId>>::Ok(std::move(params));
}

/**
 * @brief 解析一个函数定义，完成形参/函数体作用域并在成功后追加 FuncDecl。
 *
 * @par Grammar
 * @code
 * function-definition:
 *     ( 'int' | 'void' ) identifier parameter-list compound-statement
 * @endcode
 *
 * 当前没有函数原型、返回指针、函数指针、inline/static 等存储类说明符；
 * 返回类型只接受 int/void，函数体必须是花括号复合语句。全局命名空间中的
 * main 只允许 int 返回类型。
 *
 * @pre current_token_ 为 KwInt 或 KwVoid；否则不消费 token 并返回 ExpectedReturnType。
 * @post 成功时消费返回类型、名字、形参表和整个函数体；current_token_ 指向函数
 *       定义后的下一个顶层 token；在 functions 表追加 FuncDecl，函数名直接
 *       借用源码标识符文本。
 * @return FuncDeclId；名字/形参/函数体解析失败、函数名与枚举常量重名
 *         （DuplicateName）或 FuncTable 追加失败时返回错误。
 * @par Algorithm
 * 1. 消费 int/void，解析 identifier；与枚举常量查重，并检查“全局 main 必须返回 int”；
 * 2. 构造 ScopeGuard（函数作用域），解析 parameter_list 绑定形参；
 * 3. 解析 compound_stmt，函数体与形参共享这一个函数作用域；
 * 4. 函数体完成后才调用 FuncTable::add_function，把返回类型、参数范围、
 *    body 和 current_namespace_ 写入一个 FunctionDecl。
 * @note 函数名先与枚举常量查重，随后 main 类型检查发生在参数表之前，因此
 *       `void main(...)` 在 '(' 处返回 MainMustReturnInt；参数和函数体均不会被
 *       解析。函数名本身不加入 Scope；函数体内的调用由 postfix() 在当前命名空间
 *       的 FuncTable 中查找，当前函数要等函数体解析完成后才登记，因此不支持
 *       递归，也不能调用后面才定义的函数。
 * @note 函数定义只在成功后追加函数；出错时 ScopeGuard 仍恢复形参绑定，但
 *       已经追加的 VarDecl/语句/表达式节点留在 TranslationUnit 表中。
 * @warning 函数体解析使用调用方当前的 current_namespace_；在命名空间外直接调用
 *          function_definition() 也可以解析，不要求函数名为 main，但没有顶层变量/
 *          原型等其他声明。Parser 不拒绝同一命名空间内的重复函数定义；同名函数
 *          被调用时 postfix() 返回 OverloadUnsupported，而不是选择其中一个。
 */
CodeResult<FuncDeclId> Parser::function_definition() noexcept {
    TypeId return_type;
    if (consume(TokenKind::KwInt)) {
        return_type = ast::int_type;
    } else if (consume(TokenKind::KwVoid)) {
        return_type = ast::void_type;
    } else {
        return make_error_code(ParserError::ExpectedReturnType);
    }
    const auto name = TRY(identifier());
    if (enumerator(name)) return make_error_code(ParserError::DuplicateName);
    if (name == "main" &&
        current_namespace_ == unit_.namespaces.global() &&
        return_type != ast::int_type) {
        return make_error_code(ParserError::MainMustReturnInt);
    }

    ScopeGuard guard(scope_);
    const auto params = TRY(parameter_list());
    // 函数体解析完成后才有 FuncDeclId。嵌套语句只需要知道返回类型。
    const StmtId body = TRY(compound_stmt(return_type));

    const FuncDeclId id = unit_.functions.add_function(name, return_type, params, body, current_namespace_);
    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<FuncDeclId>::Ok(id);
}

/**
 * @brief 按当前 token 分派并解析一条语句。
 *
 * @par Grammar
 * @code
 * statement:
 *     return-statement
 *     compound-statement
 *     if-statement
 *     while-statement
 *     do-while-statement
 *     for-statement
 *     'break' ';'
 *     'continue' ';'
 *     expression-statement
 * @endcode
 *
 * 复合语句分支进入 ScopeGuard 后调用 compound_stmt；声明语句只由
 * compound_stmt 在遇到局部声明时单独分派，或由 for_stmt 解析 init 时单独分派，
 * 因此不能直接作为这里的一个分支出现。for 由 for_stmt 处理（循环头作用域在
 * for_stmt 内建立）；switch/goto、标签和局部声明语句分支暂未实现。
 *
 * @pre current_token_ 指向语句起点。
 * @post 成功时消费恰好一条语句（包含其分号或右花括号）；current_token_ 指向
 *       下一条语句的首个 token。
 * @return StmtId；失败时返回内部分派函数的错误（包括 BreakOutsideLoop、
 *         ContinueOutsideLoop 和 for/while/if 的错误），已消费 token 不回滚。
 * @note return_type 会传给 return/if/while/do/for 和嵌套块，以区分 void 和非
 *       void 函数的 return 形式；不写入 Stmt 节点。'{' 分支和 for 分支会
 *       创建/恢复作用域（后者在 for_stmt 内）；单条 return/if/while/do/
 *       expression 分支不会隐式创建作用域。break/continue 只在 loop_depth_ > 0
 *       （循环体内）被接受，否则返回 BreakOutsideLoop/ContinueOutsideLoop 且不
 *       消费该关键字。
 */
CodeResult<StmtId> Parser::stmt(TypeId return_type) noexcept {
    switch (current_token_.kind) {
    case TokenKind::KwReturn:
        return return_stmt(return_type);

    case TokenKind::LBrace:{
        ScopeGuard scope(scope_);
        return compound_stmt(return_type);
    }
    case TokenKind::KwIf:
        return if_stmt(return_type);
    case TokenKind::KwWhile:
    case TokenKind::KwDo:
        return while_stmt(return_type);
    case TokenKind::KwBreak:
    case TokenKind::KwContinue: {
        const bool is_break = current_token_.kind == TokenKind::KwBreak;
        if (loop_depth_ == 0) {
            return make_error_code(is_break ? ParserError::BreakOutsideLoop
                                            : ParserError::ContinueOutsideLoop);
        }
        advance();
        if (!consume(TokenKind::Semicolon)) {
            return make_error_code(ParserError::ExpectedSemicolon);
        }
        const StmtId id = unit_.statements.loop_jump(
            is_break ? StmtKind::Break : StmtKind::Continue);
        if (!id.valid()) return make_error_code(ParserError::Invalid);
        return CodeResult<StmtId>::Ok(id);
    }
    case TokenKind::KwFor:
        return for_stmt(return_type);
    default:
        return expression_stmt();
    }
}

/**
 * @brief 解析花括号复合语句；调用方负责作用域进入与恢复。
 *
 * @par Grammar
 * @code
 * compound-statement:
 *     '{' compound-item* '}'
 * compound-item:
 *     declaration-statement
 *     statement
 * @endcode
 *
 * @pre current_token_ 为 '{'；调用方已按需要进入作用域（例如 stmt 的 '{'
 *       分支或 function_definition 的函数作用域）。
 * @post 成功时消费 '{'、所有子语句和匹配的 '}'；current_token_ 指向 '}' 后
 *       的下一个 token；返回 compound StmtId，子语句 ID 按顺序存入
 *       StmtTable::children_ 的连续区间。
 * @return StmtId；缺少 '{' 返回 ExpectedLBrace；循环中遇到 End 返回
 *         UnexpectedEnd；子语句/表追加失败返回对应错误。
 * @par Algorithm
 * 消费 '{' 后循环尝试消费 '}'；若当前为 End 立即报 UnexpectedEnd；若当前为
 * KwInt、KwStruct 或 KwEnum 则调用 declaration_stmt，否则调用 stmt(return_type)。所有子节点成功
 * 收集后调用 StmtTable::compound，一次性复制子编号区间。
 * @note 本函数自己不构造 ScopeGuard：嵌套块由 stmt 的 '{' 分支进入/离开，
 *       函数体直接沿用 function_definition 的函数作用域。因此顶层函数块的
 *       局部变量和形参在同一作用域中，嵌套块则可遮蔽外层名字。
 * @warning 局部声明只识别 KwInt、KwEnum、KwStruct 起始的 token。char/float/
 *          double 等不以这三种 token 起始的声明会被当作语句解析并失败（通常报
 *          ExpectedExpression）；`int *p;` 虽从 KwInt 开始，但 declaration_stmt
 *          只解析一个名字，会在 '*' 处报 ExpectedIdentifier。错误时已经追加的
 *          子语句/声明不回滚。
 */
CodeResult<StmtId> Parser::compound_stmt(TypeId return_type) noexcept {
    if (!consume(TokenKind::LBrace)) {
        return make_error_code(ParserError::ExpectedLBrace);
    }
    std::vector<StmtId> children;
    while (!consume(TokenKind::RBrace)) {
        if (current_token_.kind == TokenKind::End) {
            return make_error_code(ParserError::UnexpectedEnd);
        }
        if (current_token_.kind == TokenKind::KwInt ||
            current_token_.kind == TokenKind::KwEnum ||
            current_token_.kind == TokenKind::KwStruct) {
            children.push_back(TRY(declaration_stmt()));
        } else {
            children.push_back(TRY(stmt(return_type)));
        }
    }
    const StmtId res = unit_.statements.compound(children);
    if (!res.valid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<StmtId>::Ok(res);
}

/**
 * @brief 解析表达式语句。
 *
 * @par Grammar
 * @code
 * expression-statement:
 *     ';'
 *     expression ';'
 * @endcode
 *
 * @pre current_token_ 指向表达式起点或空语句的分号。
 * @post 成功时消费表达式和分号，追加 StmtKind::Expression 节点；current_token_
 *       指向下一条语句首 token。
 * @return StmtId；表达式非法或分号缺失时返回错误。
 * @note 空语句（如 do ; while (...) 或 for 的空 init）使用无效 ExprId。
 *       表达式可以包含赋值；不要求表达式具有副作用或非空类型。
 * @warning 表达式失败时已消费的前缀 token 和已追加表达式节点不回滚；缺少
 *          分号时错误位置停在当前 token。
 */
CodeResult<StmtId> Parser::expression_stmt() noexcept {
    ExprId value{};
    if (current_token_.kind != TokenKind::Semicolon) {
        value = TRY(expr());
    }
    if (!consume(TokenKind::Semicolon)) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    const StmtId id = unit_.statements.expressions(value);
    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(id);
}

/**
 * @brief 解析 return 语句；形式由当前函数返回类型决定。
 *
 * @par Grammar
 * @code
 * return-statement:
 *     'return' ';'
 *     'return' value-expression ';'
 * @endcode
 *
 * 实际限制是：
 * - return_type == void 时只接受第一条产生式；
 * - return_type != void 时只接受第二条产生式。
 *
 * @pre current_token_ 通常为 KwReturn（stmt 已按 token 分派）。
 * @post 成功时消费 return、可选表达式和分号，追加 Return Stmt；current_token_
 *       指向下一条语句首 token。void 函数的 value 使用默认无效 ExprId。
 * @return StmtId；失败时按情况返回 ExpectedReturn、ExpectedExpression、
 *         ReturnValueInVoid、VoidValue、ExpectedSemicolon 或表错误。
 * @par Algorithm
 * 消费 'return'；仅当返回类型非 void 时调用 value_expr() 取得返回值。随后要求
 * 分号；void 函数若在 return 后看到表达式起始 token（既非 '}' 也非 End），
 * 不解析该表达式而返回 ReturnValueInVoid；否则按缺少分号返回 ExpectedSemicolon。
 * @note StmtKind::Return 不保存返回类型；类型由调用上下文提供。解析器也不验证
 *       表达式类型与函数返回类型兼容。
 * @warning 非 void 函数的裸 `return;` 会由 value_expr() 在分号处报 ExpectedExpression；
 *          非 void 函数写 `return voidcall();` 时由 value_expr() 报 VoidValue。
 *          void 函数的 `return }` 缺分号报 ExpectedSemicolon，而不是
 *          ReturnValueInVoid；`return expr;` 被拒绝时表达式 token 不会被消费。
 */
CodeResult<StmtId> Parser::return_stmt(TypeId return_type) noexcept {
    if (!consume(TokenKind::KwReturn)) {
        return make_error_code(ParserError::ExpectedReturn);
    }
    // return; 没有表达式，保留默认的无效 ExprId。
    ExprId value{};
    if (return_type != ast::void_type) {
        value = TRY(value_expr());
    }
    if (!consume(TokenKind::Semicolon)) {
        if (return_type == ast::void_type && current_token_.kind != TokenKind::RBrace &&
            current_token_.kind != TokenKind::End) {
            return make_error_code(ParserError::ReturnValueInVoid);
        }
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    const StmtId id = unit_.statements.return_stmt(value);
    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(id);
}

/**
 * @brief 解析翻译单元直到 End。
 *
 * @par Grammar
 * @code
 * translation-unit:
 *     declaration* end-of-file
 * @endcode
 *
 * @pre 已调用 open_main_file() 并成功；current_token_ 为文件首个 PPToken。
 * @post 成功时所有顶层声明都已被消费且 current_token_ 为 End；不额外消费 End
 *       或继续 advance。
 * @return 成功 Ok；任一 declaration 失败时立即返回该错误。
 * @par Algorithm
 * while (current_token_ != End) TRY_VOID(declaration())。
 * @note 顶层接受函数定义、C 标签定义和 C++ 命名空间定义；空文件返回 Ok。
 * @warning 失败时 current_token_ 指向首个出错的 token；已读 token、已追加
 *          的 AST/命名空间/函数不会被 TRY_VOID 回滚。仅调度 top-level 声明，
 *          不重置 current_namespace_ 或 scope_。
 */
CodeResult<void> Parser::translation_unit() noexcept {
    while (current_token_.kind != TokenKind::End) {
        TRY_VOID(declaration());
    }

    return CodeResult<void>::Ok();
}

/**
 * @brief 解析一个顶层声明。
 *
 * @par Grammar
 * @code
 * declaration:
 *     function-definition
 *     namespace-definition
 *     tag-definition
 * @endcode
 *
 * @pre current_token_ 指向声明起点。
 * @post 成功时消费恰好一个定义；current_token_ 指向下一个
 *       顶层 token。其他 token 不消费并返回 unsupported(current_token_.kind)。
 * @return 成功 Ok；子解析失败返回其错误；不支持的关键字/标识符返回
 *         lib/unsupported.hpp 的 error_code（类别名为 "unsupported"）。
 * @par Algorithm
 * switch：KwInt/KwVoid -> function_definition()；KwNamespace -> namespace_definition()；
 * Language::C 下的 KwStruct/KwEnum -> tag_definition()；其他（包括 C++ 模式下的
 * KwStruct/KwEnum）-> unsupported(current_token_.kind)。
 * @note 当前没有全局变量定义、函数原型、using/typedef、模板、类或语句；
 *       C 模式下 namespace 是普通 Identifier，因此顶层 namespace 文本会走
 *       unsupported 分支，只有 C++ 模式词法产生 KwNamespace 才能进入
 *       namespace_definition。标签定义当前只允许在 C 模式出现；C++ 模式下的
 *       struct/enum 会被 unsupported 拒绝。
 * @warning unsupported 分支不消费出错的 token；已进入函数/命名空间定义时
 *          可能已经消费前缀并追加部分 AST。
 */
CodeResult<void> Parser::declaration() noexcept {
    switch (current_token_.kind) {
        case TokenKind::KwStruct:
        case TokenKind::KwEnum:
            if (unit_.language != Language::C) return unsupported(current_token_.kind);
            return tag_definition();
        case TokenKind::KwInt:
        case TokenKind::KwVoid:
            TRY_VOID(function_definition());
            return CodeResult<void>::Ok();
        case TokenKind::KwNamespace:
            return namespace_definition();
        default:
            return unsupported(current_token_.kind);
    }
}

/**
 * @brief 解析命名空间定义，并在声明体期间切换 current_namespace_。
 *
 * @par Grammar
 * @code
 * namespace-definition:
 *     'namespace' identifier? '{' declaration* '}'
 * @endcode
 *
 * @pre current_token_ 为 KwNamespace（声明分派保证；函数内用条件 advance 防守）。
 * @post 成功时消费 namespace 关键字、可选名字、左花括号、所有声明和右花括号；
 *       current_namespace_ 恢复为进入前的 NamespaceId；current_token_ 指向
 *       命名空间后的下一个顶层 token。
 * @return 成功 Ok；缺少 '{' 返回 ExpectedLBrace，声明体在 End 前缺少 '}' 返回
 *         ExpectedRBrace，子声明或 NamespaceTable 失败返回其错误。
 * @par Algorithm
 * 消费 KwNamespace；若当前为 Identifier 则消费它作为名字（否则匿名）；
 * 消费 '{'；调用 NamespaceTable::get_or_create(current_namespace_, name)，随后用
 * NamespaceGuard 把 current_namespace_ 切到子命名空间；循环消费声明直到 '}'，
 * 循环中遇到 End 返回 ExpectedRBrace；最后 guard 析构恢复旧命名空间。
 * @note 同名命名空间会复用已存在的子节点；匿名命名空间以空名字表示。
 *       当前不支持 `namespace A::B`、命名空间别名、using 指令或命名空间内
 *       变量；声明体中可以再出现 namespace-definition 形成嵌套命名空间。函数
 *       定义通过 current_namespace_ 记录所属命名空间；解析期查找函数只查当前
 *       命名空间，不向上层命名空间查找。
 * @warning get_or_create 发生在解析声明体之前，因此声明体失败时 NamespaceTable
 *          中仍保留已创建的命名空间节点；NamespaceGuard 只恢复 current_namespace_，
 *          不删除节点。若该私有函数被非 KwNamespace token 直接调用，会跳过
 *         关键字检查并按可选标识符/花括号解析。
 */
CodeResult<void> Parser::namespace_definition() noexcept {
    if (current_token_.kind == TokenKind::KwNamespace) {
        advance();
    }
    std::string_view name = {};
    if (current_token_.kind == TokenKind::Identifier) {
        name = current_token_.text;
        advance();
    }

    if (!consume(TokenKind::LBrace)) {
       return make_error_code(ParserError::ExpectedLBrace);
    }

    const NamespaceId child =
        unit_.namespaces.get_or_create(current_namespace_, name);

    if (!child.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    NamespaceGuard guard{current_namespace_, child};
    while (!consume(TokenKind::RBrace)) {
        if (current_token_.kind == TokenKind::End) {
            return make_error_code(ParserError::ExpectedRBrace);
        }

        TRY_VOID(declaration());
    }

    return CodeResult<void>::Ok();
}

/**
 * @brief 解析局部 int、enum 或 struct 声明。
 * @par Grammar
 * @code
 * declaration-statement:
 *     'int' identifier ('=' value-expression)? ';'
 *     'enum' identifier identifier ('=' value-expression)? ';'
 *     'struct' identifier identifier ('=' '{' record-initializer? '}')? ';'
 * @endcode
 *
 * 局部 struct 声明由 record_local() 展开为字段声明组；enum 分支要求标签已在
 * 文件作用域定义，并用标签的整数表示作为变量类型。标量初始化器和字段初始化值
 * 都经 value_expr()，void 被拒绝。
 *
 * @pre current_token_ 为 KwInt、KwEnum 或 KwStruct；当前已有 Scope mark（复合语句
 *       块、函数体或 for 循环头作用域）。
 * @post 成功时消费到分号；标量返回 Declaration 节点，局部 struct 返回字段声明组
 *       （StmtKind::Compound）。局部 struct 的对象名和字段由 record_local() 追加并绑定。
 * @return 声明对应的 StmtId；类型/标签/名字/初始化或表追加失败时传播错误。
 * @par Algorithm
 * KwInt 时经 type_specifier() 取 int；否则消费 enum/struct 关键字并按标签名在
 * TypeTable 中查找（未找到或种类不符返回 UnknownTag）；struct 直接交给
 * record_local()，enum 取标签 base 后继续标量路径。标量路径追加 VarDecl 并
 * Scope::bind，解析可选初始化器，消费分号并追加 Declaration 节点。
 * @note 绑定发生在初始化表达式解析之前，因此 `int x = x;` 在解析期能解析到
 *       自身（C 的声明点规则）；Parser 不检查初始化器类型或是否已初始化。
 *       同名内层声明允许遮蔽外层，同一作用域的标量重复绑定由 Scope::bind 拒绝
 *       并返回 Invalid；局部 struct 对象名重复由 record_local() 返回 DuplicateName。
 *       局部变量可遮蔽文件作用域的枚举常量和函数名。
 * @warning 失败时 VarDecl、类型/表达式节点和已消费 token 都不回滚；作用域绑定
 *          在包含该声明的 ScopeGuard 退出时恢复，但变量表项保留。局部声明只支持
 *          上述三种起始 token 和 int/enum/struct 标量；不支持 char/float/double、
 *          局部指针、数组、多个逗号分隔声明符、const/static 等限定符。局部 struct
 *          只支持 `= { ... }` 初始化或不写初始化器，不支持用表达式整体初始化。
 */
CodeResult<StmtId> Parser::declaration_stmt() noexcept {
    TypeId type;
    if (current_token_.kind == TokenKind::KwInt) {
        type = TRY(type_specifier());
    } else {
        const bool record = current_token_.kind == TokenKind::KwStruct;
        advance();
        const auto* tag = unit_.types.find_tag(TRY(identifier()));
        const auto kind = record ? TypeKind::Record : TypeKind::Enum;
        if (!tag || unit_.types.get(tag->type)->kind != kind)
            return make_error_code(ParserError::UnknownTag);
        if (record) return record_local(*tag);
        type = unit_.types.get(tag->type)->base;
    }
    const auto name = TRY(identifier());

    const VarDeclId id = unit_.variables.add(name, type, VarKind::Local);

    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    if (!scope_.bind(name, id)) {
        return make_error_code(ParserError::Invalid);
    }

    ExprId initializer{};

    if (consume(TokenKind::Assign)) {
        initializer = TRY(value_expr());
    }

    if (!consume(TokenKind::Semicolon)) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    const StmtId stmt_id = unit_.statements.declaration(id, initializer);

    if (!stmt_id.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(stmt_id);
}
/**
 * @brief 按 Prefix/Infix/Postfix/SExpr 格式打印表达式树。
 *
 * @param root 表达式树根编号；必须属于 unit_.expressions。
 * @param format 输出格式枚举。
 * @param out 输出流。
 * @return 成功 Ok；root 无效/遍历失败返回 std::errc::invalid_argument；
 *         format 不在枚举范围内时也返回 std::errc::invalid_argument。
 * @pre root 有效，out 处于可写状态；表达式表在其间不扩容。
 * @post 不修改 Parser、TranslationUnit 或 current_token_，不消费 token。
 * @par Algorithm
 * Prefix/Infix/Postfix 使用 traverse_ast 的对应顺序和普通节点 visitor；
 * SExpr 在 VisitEvent 的 Enter/Leave 事件上构造括号前缀表示，Between 事件不输出
 * 内容；traverse_ast 会在 Between 事件把 Call 的直接实参压入工作栈。visitor 对
 * Integer 打印数值；DeclRef 打印绑定的变量名，字段引用打印成 `对象名.字段名`；
 * Call 打印被调函数名；其他节点打印 token_spelling(op)。traverse_ast 用显式工作栈，
 * 因此深表达式不会占用 C++ 调用栈。
 * @note Prefix/Infix/Postfix 分别先输出 "PreOrder: \n"、"InOrder: \n"、
 *       "PostOrder: \n"；SExpr 没有标题。输出顺序与 ExprTable 的后序布局无关，
 *       只依赖子节点编号。Call 的实参不在 Expr::children 中，而是按 ExprTable
 *       的实参区间在源码顺序下遍历；零实参调用输出 `(name)`。
 * @warning SExpr 的 Integer 按 int64 输出（超出 int64 的 IntegerValue 会按有符号
 *          数转换），Prefix/Infix/Postfix 直接输出 IntegerValue（uint64）。
 * @see traverse_ast
 */
CodeResult<void> Parser::dump_expr(ExprId root, DumpFormat format, std::ostream& out) const {
    auto print_name = [this, &out](VarDeclId id) {
        const auto* decl = unit_.variables.get(id);
        if (const auto* object = unit_.variables.get(decl->object))
            out << object->name << '.';
        out << decl->name;
    };
    auto print_op = [this, &out](const Expr& node) {
        if (node.kind == ExprKind::Call) {
            out << unit_.functions.get(node.call.callee)->name;
        } else {
            out << token_spelling(node.op);
        }
    };
    auto visitor = [&print_name, &print_op, &out](const Expr& node) {
        if (node.kind == ExprKind::Integer) {
            out << node.integer_value;
        } else if (node.kind == ExprKind::DeclRef) {
            print_name(node.declaration);
        } else {
            print_op(node);
        }
        out << ' ';
    };

    auto visit = [root, &print_name, &print_op, &out](ExprId id, const Expr& node, VisitEvent event) {
        if (event == VisitEvent::Enter) {
            // 每个子表达式前加一个空格，零实参调用也不会产生尾随空格。
            if (id != root) out << ' ';
            if (node.kind == ExprKind::Integer) {
                out << static_cast<std::int64_t>(node.integer_value);
            } else if (node.kind == ExprKind::DeclRef) {
                print_name(node.declaration);
            } else {
                out << '(';
                print_op(node);
            }
        } else if (event == VisitEvent::Leave &&
                   node.kind != ExprKind::Integer && node.kind != ExprKind::DeclRef) {
            out << ')';
        }
    };

    switch (format) {
    case DumpFormat::Prefix:
        out << "PreOrder: \n";
        return traverse_ast<TraversalOrder::PreOrder>(unit_.expressions, root, visitor);
    case DumpFormat::Infix:
        out << "InOrder: \n";
        return traverse_ast<TraversalOrder::InOrder>(unit_.expressions, root, visitor);
    case DumpFormat::Postfix:
        out << "PostOrder: \n";
        return traverse_ast<TraversalOrder::PostOrder>(unit_.expressions, root, visitor);
    case DumpFormat::SExpr:
        return traverse_ast<TraversalOrder::Events>(unit_.expressions, root, visit);
    }
    return std::make_error_code(std::errc::invalid_argument);
}
