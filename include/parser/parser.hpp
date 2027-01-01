/**
 * @file parser.hpp
 * @brief TTC 递归下降语法分析器的公共接口、状态与所有权边界。
 *
 * Parser 以一个已登记到 FileTable 的源文件为输入，通过内部 Preprocessor
 * 取得预处理后的 PPToken 流，并把声明、函数、语句、表达式、变量、类型和
 * 命名空间写入调用方提供的 TranslationUnit。Parser 只维护当前 token
 * （one-token lookahead），不回溯、不额外预读；宏展开所需的预读留在
 * Preprocessor 内部。解析过程不求值、不生成 IR。
 *
 * @par 输入与输出
 * - 输入：FileTable 中的源文件（open_main_file 只查找已登记文件，不直接读盘），
 *   以及 TranslationUnit 的 language 和 namespaces 初始表。
 * - 输出：TranslationUnit 中的 AST 节点/编号；错误通过 CodeResult 模板返回
 *   ParserError 或 unsupported() 的 error_code。
 *
 * @par Parser 持有的状态
 * - arena_：Parser 生存期内存，供 Preprocessor 保存宏展开数据和合成 token；
 * - preprocessor_：预处理/词法 token 流，借用 arena_ 和 FileTable；
 * - current_token_：当前 PPToken，所有语法决策的唯一视点；
 * - current_namespace_：当前所在命名空间（命名空间定义期间临时切换）；
 * - unit_：调用方拥有的 AST 输出；
 * - scope_：当前函数/块/循环头作用域的变量绑定，支持内层遮蔽；
 * - loop_depth_：正在解析的循环体层数，只有大于 0 时 break/continue 合法；
 * - argument_stack_：嵌套直接调用期间暂存各层直接实参，退出调用时恢复长度；
 * - enumerators_：文件作用域的枚举常量名到 int 值表，仅在 Parser 解析期使用。
 *
 * @par TranslationUnit 拥有的数据
 * functions、statements、expressions、variables、types、namespaces 六张表，
 * 以及 language。Parser 不拥有这些表，也不拥有 FileTable。
 *
 * @par 与其他模块的职责边界
 * - Lexer/Preprocessor：Lexer 只负责原始 token；Preprocessor 负责文件状态、
 *   宏展开和指令处理并返回 PPToken。Parser 只通过 advance()/consume() 操作
 *   current_token_，不直接访问 Lexer。
 * - Sema：Parser 调用 sema::integer_promotion、usual_arithmetic_conversion
 *   验证整数运算类型，并用 Scope/ScopeGuard 做词法作用域绑定；没有独立
 *   语义分析 pass。
 * - Evaluator/IRBuilder：Parser 不进行求值、常量折叠或 IR 降级；它们消费
 *   TranslationUnit 中已解析的 AST 和类型表。
 *
 * @par 生命周期
 * 函数/变量名通常借用 FileTable 的源码缓冲区；Parser 析构后 AST 节点和编号
 * 仍有效，但 FileTable 必须比 AST 使用者活得久。Parser 的 Arena 当前保存
 * 预处理器宏体/展开数组和 __LINE__ 合成文本；若未来宏特性合成新的标识符，
 * 其存储必须延长到 TranslationUnit 使用期结束。
 *
 * @warning 一个 Parser 实例预期只打开一个主文件；open_main_file 只重置
 * Preprocessor 的文件/词法状态（含宏定义和展开栈，仅保留内建宏），不重置已有的
 * scope_、loop_depth_、argument_stack_、enumerators_、current_namespace_ 或 AST 表。
 * 进入任何需要 bind 的作用域前，必须已有有效的 Scope mark。
 */

#pragma once

#include "lib/arena.hpp"
#include "lib/source_file.hpp"
#include "preprocessor/preprocessor.hpp"
#include "units/translation.hpp"
#include "lib/result.hpp"
#include "sema/scope.hpp"

#include <cstddef>
#include <iosfwd>
#include <string_view>
#include <vector>

/**
 * @brief dump_expr 的表达式遍历格式。
 */
enum class DumpFormat : std::uint8_t {
    Prefix,   ///< 先序：父节点在子节点之前。
    Infix,    ///< 中序：在左右子树之间访问父节点。
    Postfix,  ///< 后序：子节点在父节点之前。
    SExpr,    ///< 事件遍历（Enter/Between/Leave），输出带括号的 S-expression。
};

/**
 * @brief 从 PPToken 流构造 TranslationUnit AST 的递归下降解析器。
 *
 * 解析函数按产生式递归下降，返回 AST 编号或 CodeResult 错误；成功的解析
 * 函数消费恰好属于自己的 token，不预读后续 token。没有独立的 lookahead
 * 队列：current_token_ 始终是唯一当前 token，advance() 从 Preprocessor 取
 * 下一个 token，consume() 仅做“匹配则消费”的检查。
 *
 * @invariant current_token_ 表示下一次消费位置；解析函数只在匹配时消耗当前 token。
 * @invariant arena_ 声明在 preprocessor_ 之前，preprocessor_ 借用 arena_ 与
 *           FileTable；unit_ 引用的 TranslationUnit 必须比 Parser 活得久。
 * @invariant 已追加到 TranslationUnit 各表的节点/声明不会因后续解析失败而
 *           回滚；错误返回时只恢复作用域、命名空间、实参临时栈与循环体深度
 *           （ScopeGuard、NamespaceGuard、call_expr 的局部清理和 loop_body），
 *           token 与表内容保留失败前的部分结果。
 * @note 具体文法、失败时 token 位置和算法见 src/parser/parser.cpp 中的定义。
 * @warning Scope::bind 依赖进入作用域时压入的 mark；Parser 只在函数、复合语句块
 *          或 for 循环头作用域内绑定名字。默认构造的 Scope 没有 mark。
 */
class Parser {
public:
    /**
     * @brief 构造解析器，建立预处理器、全局命名空间和空作用域。
     * @param files 源文件表；必须比 Parser 和 AST 的 string_view 使用者活得久。
     * @param unit 输出翻译单元；language/namespaces 必须已初始化，且比 Parser 活得久。
     * @pre unit.namespaces 已构造（NamespaceTable 构造时创建 global()）。
     * @post current_token_ 为 Invalid；preprocessor_ 使用 arena_ 与 files 初始化。
     * @note 初始化列表按成员声明顺序执行：arena_ 先于 preprocessor_ 构造；
     *       unit.language 只在构造 Preprocessor 时读取一次。
     */
    explicit Parser(FileTable& files, TranslationUnit& unit)
    : preprocessor_(arena_, files, unit.language),
      current_namespace_(unit.namespaces.global()),
      unit_(unit) {}

    /**
     * @brief 打开主文件并预取第一个 PPToken。
     * @param path FileTable 中已登记的源文件路径。
     * @return 成功返回 true 且 current_token_ 为文件首个 PPToken（空文件为 End）；
     *         失败返回 false，current_token_ 保持原值。
     * @pre path 已通过 FileTable::add 登记；Preprocessor 不在这里访问文件系统。
     * @post 成功时 token 流位于文件开头；不解析任何产生式。
     * @note 只重置 Preprocessor 的文件/词法状态（清空现有宏定义和展开栈，保留
     *       内建宏）；scope_、loop_depth_、argument_stack_、enumerators_、
     *       current_namespace_ 和翻译单元表不变。
     */
    bool open_main_file(std::string_view path) {
        if (!preprocessor_.open_main_file(path)) {
            return false;
        }
        advance();
        return true;
    }

    /// 返回当前 PPToken 的只读引用；下一次 advance()/consume() 会覆盖该 token。
    [[nodiscard]] const PPToken& current_token() const noexcept { return current_token_; }

    /**
     * @brief 解析完整表达式（assignment-expression）。
     * @par Grammar
     * @code
     * expression:
     *     assignment-expression
     * @endcode
     * @pre current_token_ 指向表达式起点。
     * @post 成功时消费整个表达式的 token；停在第一个不属于表达式的 token。
     * @return 表达式 ExprId；失败返回 ParserError/错误码，current_token_ 停在出错位置。
     * @note 仅等价于 assignment()，不要求后面是 End、分号或右括号；调用方按上下文
     *       处理剩余 token。
     */
    CodeResult<ExprId> expr() noexcept {
       return assignment();
    }
    /**
     * @brief 只解析 additive-expression 层级。
     * @pre current_token_ 指向 multiplicative-expression 起点。
     * @post 成功时消费加减链；遇到比较、相等、逻辑、赋值或其他层级 token 时停止且不消费。
     * @return additive-expression 的 ExprId；左结合，失败位置见 parser.cpp。
     */
    CodeResult<ExprId> additive() noexcept;
    /**
     * @brief 解析一条语句。
     * @param return_type 当前函数返回类型，用于 return 形式检查并向嵌套分支传递；
     *        默认 ast::int_type 适用于表达式/语句级测试。
     * @pre current_token_ 指向语句起点。
     * @post 成功时消费完整语句，current_token_ 指向其后的第一个未消费 Token。
     * @return StmtId；失败时按遇到的位置返回错误，已消费 token 不恢复。
     * @note '{' 分支会进入/离开 ScopeGuard，for 语句分支由 for_stmt 建立循环头
     *       作用域；单条 return/if/while/do/expression 分支不隐式创建作用域。
     *       break/continue 只在 loop_depth_ > 0 时被接受。return_type 会传给
     *       return/if/while/do/for 和嵌套块，但不会写入 Stmt 节点。
     */
    CodeResult<StmtId> stmt(TypeId return_type = ast::int_type) noexcept;
    /**
     * @brief 解析一个函数定义并追加 FuncDecl。
     * @pre current_token_ 为 'int' 或 'void'（否则 ExpectedReturnType）。
     * @post 成功时消费返回类型、名字、形参表和完整复合语句；在 functions 表末尾追加函数。
     * @return FuncDeclId；函数体解析完成后才追加，因此失败时通常不会新增函数。
     * @note 当前只支持 int/void 返回类型和带花括号的定义；不解析原型、函数指针或返回指针。
     *       函数名不加入 Scope；函数体在 FuncTable 中查不到当前函数，因此递归和
     *       先调用后定义均不支持。
     * @warning Parser 不拒绝同一命名空间内的重复函数定义；解析期调用遇到多个同名候选
     *          时返回 OverloadUnsupported，而不会按声明顺序选择。
     */
    CodeResult<FuncDeclId> function_definition() noexcept;
    /**
     * @brief 解析当前文件直到 End。
     * @pre 已调用 open_main_file 且 current_token_ 为第一个 token。
     * @post 成功时 current_token_ 为 End；消费所有顶层声明；不要求也不消费额外 token。
     * @return 成功 Ok；失败返回首个错误，current_token_ 停在出错 token。
     * @note 顶层只接受函数定义、C 标签定义和命名空间定义；空文件成功。
     */
    CodeResult<void> translation_unit() noexcept;

    /**
     * @brief 用指定遍历顺序把表达式树打印到 ostream。
     * @param root 要打印的表达式编号；必须是 unit_.expressions 中的有效节点。
     * @param format 输出格式：Prefix/Infix/Postfix 带格式标题，SExpr 输出括号前缀式。
     * @param out 输出流；调用期间必须保持有效。
     * @return 成功 Ok；root 无效、表遍历失败或 format 非法时返回错误码。
     * @pre root 及树中编号在本 TranslationUnit 内有效；out 可写。
     * @post 不修改 Parser/TU/current_token_，不消费 token；采用工作栈遍历，避免深树递归。
     * @note Call 的直接实参保存在 ExprTable 的实参区间中而不是 Expr::children 里，
     *       traverse_ast 会按源码顺序遍历它们；Call 节点的 Expr::first 恒为无效。
     * @warning 输出由 traverse_ast 的事件顺序驱动；SExpr 对超出 int64 的整数按有符号
     *          转换输出，而 Prefix/Infix/Postfix 按 IntegerValue（uint64）输出。
     */
    CodeResult<void> dump_expr(ExprId root, DumpFormat format, std::ostream& out) const;

private:
    /**
     * @brief 从 Preprocessor 取下一个 PPToken 并覆盖 current_token_。
     *
     * 解析器没有预读队列；advance() 本身不检查 token 合法性、不报告词法或
     * 预处理错误，也不保留旧 token。调用后旧的 current_token_ 引用失效；
     * 其 text 所引用的源码缓冲区仍由 FileTable 保持。
     * @pre 当前 token 尚未超出调用方预期消费范围；到达 End 后不再继续 advance。
     */
    void advance() { current_token_ = preprocessor_.next_token(); }
    /**
     * @brief 当前 token 为 kind 时消费并前进一步，否则保持不变返回 false。
     * @return true 表示匹配且已 advance；false 表示未消费。
     * @note 把“检查 + 消费”合并；需要失败时保留 token 的解析函数依赖此语义。
     */
    bool consume(TokenKind kind) {
        if (current_token_.kind != kind) return false;
        advance();
        return true;
    }
    /// 解析 identifier：当前必须为 Identifier，消费并返回借用源码的 string_view。
    CodeResult<std::string_view> identifier() noexcept;
    /// 解析 '(' 形参表 ')'，在当前 Scope 绑定形参并返回源码顺序的 VarDeclId 列表；() 与 (void) 为空表。
    CodeResult<std::vector<VarDeclId>> parameter_list() noexcept;
    /// 解析十进制整数或括号表达式。标识符、成员访问和直接调用由 postfix 处理。
    CodeResult<ExprId> primary() noexcept;
    /// 解析标识符引用、记录成员访问、枚举常量或直接函数调用；名字按 Scope → 枚举 → 当前命名空间函数查找。
    CodeResult<ExprId> postfix() noexcept;
    /// 已绑定函数名，从左括号开始解析实参并校验个数；结果产生 Call 节点。
    CodeResult<ExprId> call_expr(FuncDeclId callee) noexcept;
    /// 解析 unary-expression（右结合前缀 + - ! ~ 或 postfix）。
    CodeResult<ExprId> unary() noexcept;
    /// 解析 multiplicative-expression（左结合 * / %）。
    CodeResult<ExprId> multiplicative() noexcept;
    /// 解析 return-statement；return_type 决定是否允许/要求返回值。
    CodeResult<StmtId> return_stmt(TypeId return_type) noexcept;
    /// 解析文件作用域的具名 enum 或 struct 定义。
    CodeResult<void> tag_definition() noexcept;
    /// 将局部 struct 对象展开为字段声明组，并绑定对象名。
    CodeResult<StmtId> record_local(const TagDecl& tag) noexcept;
    /// 解析局部 int、enum 或 struct 声明。
    CodeResult<StmtId> declaration_stmt() noexcept;
    /// 解析 expression-statement（expression ';'）。
    CodeResult<StmtId> expression_stmt() noexcept;
    /// 解析 compound-statement（'{' ... '}'）；调用方负责作用域进入/恢复。
    CodeResult<StmtId> compound_stmt(TypeId return_type) noexcept;
    /// 解析受支持的基本类型关键字并返回内置 TypeId。
    CodeResult<TypeId> type_specifier();
    /// 在既有类型上消费零个或多个 '*'，返回指针类型（TypeTable 可复用）。
    CodeResult<TypeId> pointer_declarator(TypeId base);
    /// 解析 assignment-expression（左值限制为 DeclRef，右结合；右值经 value_expr 拒绝 void）。
    CodeResult<ExprId> assignment() noexcept;
    /// 解析要求产生值的赋值表达式；结果类型为 void 时返回 VoidValue。
    CodeResult<ExprId> value_expr() noexcept;
    /// 解析一个顶层声明（function-definition、namespace-definition 或 C 标签定义）。
    CodeResult<void> declaration() noexcept;
    /// 解析 namespace-definition，并在声明体期间切换 current_namespace_。
    CodeResult<void> namespace_definition() noexcept;
    /// 解析 if 语句（条件、then 分支和可选 else 分支）。
    CodeResult<StmtId> if_stmt(TypeId return_type) noexcept;
    /// 解析 while 和 do...while，共用条件与循环体的解析规则。
    CodeResult<StmtId> while_stmt(TypeId return_type) noexcept;
    /// 解析 for 语句；循环头有独立作用域，条件/增量可省略。
    CodeResult<StmtId> for_stmt(TypeId return_type) noexcept;
    /// 在递增 loop_depth_ 的状态下解析循环体，返回后恢复计数。
    CodeResult<StmtId> loop_body(TypeId return_type) noexcept;
    /// 解析 equality-expression（左结合 ==/!=）。
    CodeResult<ExprId> equality() noexcept;
    /// 解析 relational-expression（左结合的小于/大于/小于等于/大于等于运算）。
    CodeResult<ExprId> relational() noexcept;
    /// 解析 logical-and-expression（左结合 &&）。
    CodeResult<ExprId> logical_and() noexcept;
    /// 解析 logical-or-expression（左结合 ||）。
    CodeResult<ExprId> logical_or() noexcept;

    Arena arena_{};  ///< Parser 生存期内存；供 Preprocessor 保存宏数据/合成 token。
    Preprocessor preprocessor_;  ///< 预处理后的 PPToken 流；借用 arena_ 与 FileTable。
    PPToken current_token_{TokenKind::Invalid};  ///< 当前 token；由 open_main_file/advance 设置。
    NamespaceId current_namespace_;  ///< 当前命名空间；由 NamespaceGuard 临时切换并恢复。
    TranslationUnit& unit_;  ///< 输出 AST 与表；调用方拥有，必须比 Parser 活得久。
    Scope scope_;  ///< 函数/块/for 循环头的变量绑定；只有进入作用域后才存在 mark。
    std::size_t loop_depth_{};  ///< 正在解析的循环体层数；只有大于 0 时允许 break/continue。
    std::vector<ExprId> argument_stack_;  ///< 嵌套调用暂存各层直接实参；退出调用时恢复长度。
    struct Enumerator {
        std::string_view name;  ///< 枚举常量名，借用源码缓冲区。
        int value;              ///< 已应用显式符号与缺省自增后的值，解析期查重与查找使用。
    };
    /// 在文件作用域枚举常量表中按名字线性查找；未找到返回 nullptr。
    const Enumerator* enumerator(std::string_view name) const noexcept;
    std::vector<Enumerator> enumerators_;  ///< 文件作用域枚举常量；查找时局部变量优先，仅 Parser 解析期有效。
};
