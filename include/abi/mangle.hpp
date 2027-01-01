/**
 * @file mangle.hpp
 * @brief Itanium C++ ABI 名称修饰（mangling）接口：类型编码与函数名编码。
 *
 * 仅在 C++ 模式（-x c++）下使用：IRBuilder 对除全局 main 外的函数调用
 * mangle_function，把函数名、所在命名空间和形参类型编码为链接符号名；C 模式
 * 保持源名字不变。
 *
 * @par 数据所有权
 * 所有输入（fn、namespaces、types、params）只读借用，返回后不保存引用；返回的
 * std::string 归调用方所有。append_type 把字符直接追加到调用方提供的 out。
 *
 * @par 与其他模块的关系
 * 实现在 src/abi/mangle.cpp；类型编码表在 include/abi/itanium_type.def；主要
 * 调用方是 src/ir/ir_builder.cpp 的 IRBuilder::lower_function；结果成为
 * IRFunction 的符号名，由 x86_64 后端写入汇编标签和 .globl。
 *
 * @par 设计约束
 * 当前实现只覆盖内置类型及其指针链、普通（可嵌套）命名空间和普通函数名；
 * 不做替换压缩（substitution），不处理 cv 限定、引用、数组、记录/枚举类型、
 * 函数类型、模板、运算符名、局部名和匿名命名空间专用编码。详见 mangle.cpp。
 */
#pragma once
#include <string_view>

#include "ast/id.hpp"
#include "lib/result.hpp"
#include "ast/func.hpp"

// 只使用引用，NamespaceTable 与 TypeTable 以前置声明引入，避免增加对
// ast/namespace.hpp 和 ast/type.hpp 的包含依赖。
class NamespaceTable;
class TypeTable;

/**
 * @brief 把单个类型编码追加到 Itanium 类型编码串。
 *
 * 沿 Pointer 链逐层剥开，每层追加 'P'，直到遇到内置类型后追加其单字符编码；
 * 例如 int** 编码为 "PPi"。非指针的复合类型（Array、Function、Record、Enum）
 * 和无效 TypeId 返回 operation_not_supported。
 *
 * @param out 输出缓冲区；成功时追加完整编码，失败时可能已追加若干 'P'。
 * @param types 类型表；只读取指针链的 base，不修改。
 * @param id 待编码的 TypeId；可以不是内置类型。
 * @return 成功返回 Ok；id 无效、不是指针链或指向不支持的复合类型时返回
 *         operation_not_supported。
 * @pre types 在调用期间有效；out 可写。
 * @post 成功时 out 末尾多出恰好一个类型的编码；失败时 out 可能被部分修改，
 *       调用方应丢弃该结果。
 * @par Algorithm
 * 循环检查 ast::is_builtin_type；否则要求 TypeKind::Pointer 并沿 base 继续；
 * 到达内置类型后按 itanium_type.def 的 switch 表追加编码字符。
 * @par Complexity O(指针层数)。
 * @warning 不生成替换（如 S_）；指针类型重复出现时每次都完整展开。
 * @see mangle_function
 */
CodeResult<void> append_type(
    std::string& out,
    const TypeTable& types,
    TypeId id
);

/**
 * @brief 生成一个函数的 Itanium 链接名。
 *
 * 全局命名空间中的函数编码为 `_Z` + 源名字 + 形参编码；非全局命名空间中的
 * 函数编码为 `_Z` + `N` + 从根到叶的非全局命名空间名字 + 函数名 + `E` +
 * 形参编码。没有形参时形参编码为 `v`；非模板函数不编码返回类型。
 *
 * @param fn 函数声明；只读取 name 和 namespace_id。
 * @param namespaces 命名空间表；fn.namespace_id 必须能在表中找到。
 * @param types 类型表；用于编码 params 中的指针链。
 * @param params 形参类型序列，按声明顺序；空序列表示 `()`。
 * @return 成功返回完整编码；命名空间查不到返回 invalid_argument，形参类型不支持
 *         时传播 append_type 的 operation_not_supported。
 * @pre fn.namespace_id 有效且在 namespaces 中；params 与 fn 的形参表一致。
 * @post 不修改 namespaces、types 或 fn；返回的字符串独立于输入。
 * @par Algorithm
 * 先写 `_Z`；全局名字直接追加源名字，否则用 `N`...`E` 包裹命名空间路径和函数名；
 * 空形参表写 `v`，否则按顺序对每个形参调用 append_type。
 * @par Complexity O(名字总字节数 + 形参个数 + 指针层数)。
 * @warning 不实现替换压缩；对重复的指针形参类型，GCC/Clang 常会输出 `S_`，
 *          本实现输出完整编码，因此与这些编译器生成的 C++ 符号可能不一致。
 *          匿名命名空间（名字为空）目前被跳过，可能与同名的外层符号冲突。
 * @see append_type
 */
CodeResult<std::string> mangle_function(
    const FunctionDecl& fn,
    const NamespaceTable& namespaces,
    const TypeTable& types,
    std::span<const TypeId> params
);