/**
 * @file translation.hpp
 * @brief 翻译单元内 AST 各表的聚合及共享的 memory_resource。
 *
 * @par 数据所有权
 * TranslationUnit 拥有 functions、statements、expressions、variables、types、
 * namespaces 六张表以及语言模式；所有表在构造时接收同一个 memory_resource，
 * 表内节点之间的 ID 引用只在同一个 TranslationUnit 内有效。
 *
 * @par 与其他模块的关系
 * Parser 在解析期间向各表追加节点；Evaluator/IRBuilder/ABI/Codegen 只读地使用
 * 相应表，均不拥有 TranslationUnit。TranslationUnit 不拥有 FileTable 或源码
 * 文本，名字 string_view 的生命周期由存储文本的一方保证。
 *
 * @par 设计约束
 * 表按值存储，节点通过强类型 ID 相互引用；表扩容不会改变已有 ID，但会使借用
 * 的指针/span 失效。语言模式必须在构造 Parser 前设置；Parser 的 Preprocessor
 * 只在构造时读取一次。TranslationUnit 不负责释放源码缓冲区或执行语义检查。
 */

#pragma once

#include "ast/expr.hpp"
#include "ast/func.hpp"
#include "ast/stmt.hpp"
#include "ast/var.hpp"
#include "ast/type.hpp"
#include "ast/namespace.hpp"
#include "lib/language.hpp"
#include <memory_resource>

/**
 * @brief 一个翻译单元的六张 AST 表、语言模式和共享 pmr 资源。
 * @invariant 所有表使用同一 memory_resource；节点 ID 只在本 TranslationUnit 内有效。
 */
struct TranslationUnit {
    Language language = Language::C; ///< 词法/解析语言模式；构造 Parser 前设置。

    FuncTable functions;       ///< 函数声明与形参编号。
    StmtTable statements;      ///< 语句节点与 Compound 子语句。
    ExprTable expressions;     ///< 表达式节点、结果类型和调用实参区间。
    VarDeclTable variables;    ///< 形参、局部变量和字段声明。
    TypeTable types;           ///< 动态类型及 struct/enum 标签。
    NamespaceTable namespaces; ///< 命名空间树；index 0 为全局命名空间。

    explicit TranslationUnit(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    )
        :
        functions(mr),
        statements(mr),
        expressions(mr),
        variables(mr),
        types(mr),
        namespaces(mr){}
    };
