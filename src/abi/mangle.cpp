/**
 * @file mangle.cpp
 * @brief Itanium C++ ABI 名称修饰实现：内置类型编码、指针链、命名空间与函数。
 *
 * 本文件把 AST 中的函数声明编码为链接名。类型编码只依赖 TypeTable 的指针链和
 * ast::BuiltinType，名字编码依赖 NamespaceTable 和 FunctionDecl；编码规则来自
 * Itanium C++ ABI（GCC/Clang 在 Linux 上使用）。
 *
 * @par 数据所有权
 * 不拥有任何输入：fn 中的名字视图以及 namespaces、types 都由调用方持有，必须
 * 比本次调用活得久。append_type 直接写入调用方的 std::string；mangle_function
 * 在本地构造 std::string 并移交给调用方。
 *
 * @par 与其他模块的关系
 * 接口在 include/abi/mangle.hpp；类型编码表 include/abi/itanium_type.def 在
 * append_type 的 switch 中展开；调用方是 src/ir/ir_builder.cpp（C++ 模式下除
 * 全局 main 外的函数）；结果经 IRFunction::set_signature 成为后端符号名。
 *
 * @par 设计约束
 * - 类型只支持内置类型和指向内置类型的指针链；Array、Function、Record、Enum
 *   以及无效 TypeId 返回 operation_not_supported。
 * - 名字只支持普通源名字（长度前缀）和普通嵌套命名空间；没有替换压缩、cv 限定、
 *   引用、模板、运算符名、局部名，也不生成 GCC/Clang 对匿名命名空间使用的
 *   `_GLOBAL__N_1` 名字编码。
 * - 形参为空时输出 `v`；非模板函数不编码返回类型。
 * - 名称修饰固定采用 Itanium 规则，不读取 Platform；即使默认平台为 Win64，
 *   也不会切换为 MSVC 修饰。
 * - 编码结果必须与目标 C++ 编译器一致才能跨翻译单元链接；当前未覆盖的类型和
 *   名称组合不能保证这一点。
 */
#include "abi/mangle.hpp"
#include "ast/namespace.hpp"
#include "ast/type.hpp"

#include <string>

namespace {
/**
 * @brief 追加一个 Itanium <source-name>：十进制字节长度紧跟标识符。
 *
 * @param out 输出串。
 * @param name 标识符视图；为空时不输出任何字符。匿名命名空间走这条路径，因此
 *        名字信息会丢失。
 * @return 无。
 * @post 非空时 out 末尾追加 name.size() 的十进制表示和 name 本身。
 * @note Itanium 的长度按字节计，std::string::size() 正好匹配。
 * @par Complexity O(name.size())。
 */
void append_source_name(
    std::string &out,
    std::string_view name
) {
    if (name.empty()) {
        return;
    }

    // Itanium <source-name> = <十进制字节长度><identifier>。
    std::string length = std::to_string(name.size());
    out.append(length);
    out.append(name);
}

/**
 * @brief 按从外到内的顺序追加非全局命名空间名字。
 *
 * 先递归父命名空间，再追加当前名字；无效 id、查不到的节点和 global 节点直接
 * 返回。匿名命名空间的 name 为空，append_source_name 不输出，因此不会生成
 * GCC/Clang 使用的 `_GLOBAL__N_1` 名字形式。
 *
 * @param out 输出串。
 * @param namespaces 命名空间表。
 * @param id 起始命名空间；通常为函数的 namespace_id。
 * @pre namespaces 在调用期间有效。
 * @post 只向 out 追加字符；不修改表。
 * @return 无。
 * @par Complexity O(嵌套深度 + 名字总长度)。
 * @warning 匿名命名空间会被静默跳过，可能让不同作用域的函数得到相同修饰名。
 * @see mangle_function
 */
void append_namespace(
    std::string &out,
    const NamespaceTable &namespaces,
    NamespaceId id
) {
    if (!id.valid()) {
        return;
    }

    const auto* decl = namespaces.get(id);

    if (!decl || decl->is_global()) {
        return;
    }

    append_namespace(out, namespaces, decl->parent);
    append_source_name(out, decl->name);
}
} // namespace

/**
 * @brief 把 TypeId 编码为 Itanium 类型编码并追加到 out。
 *
 * 算法：只要当前类型不是内置类型，就要求它是 TypeKind::Pointer，追加 'P'，
 * 再沿 base 继续；到达内置类型后由 itanium_type.def 的 ABI_TYPE 表生成 switch，
 * 追加对应字符。因此只支持“若干层指针 + 内置类型”的形状。
 *
 * @param out 输出缓冲区；失败时可能已多出若干 'P'。
 * @param types 类型表；只用于读取指针的 base。
 * @param id 待编码类型。
 * @return 成功返回 Ok；类型不是内置类型、不是指针链或指向不支持的 TypeKind 时
 *         返回 operation_not_supported。
 * @pre types 在调用期间有效。
 * @post 成功时 out 追加完整编码；失败时 out 可能被部分修改。
 * @par Complexity O(指针层数)。
 * @warning 没有替换压缩；每次出现都完整展开，且不处理 const/volatile 限定。
 */
CodeResult<void> append_type(
    std::string& out,
    const TypeTable& types,
    TypeId id
) {
    // 每层指针追加一个 P；非指针复合类型或无效 TypeId 在这里失败。
    for (; !ast::is_builtin_type(id); ) {
        const Type* type = types.get(id);

        if (!type || type->kind != TypeKind::Pointer) {
            return std::make_error_code(
                std::errc::operation_not_supported);
        }

        out.push_back('P');
        id = type->base;
    }

    // 内置类型的单字符编码来自 itanium_type.def；未登记的类型落入 default。
    switch (id.index) {
#define ABI_TYPE(type, code) \
    case ast::type.index:    \
        out.push_back(code); \
        return CodeResult<void>::Ok();

#include "abi/itanium_type.def"
#undef ABI_TYPE

    default:
        return std::make_error_code(
            std::errc::operation_not_supported);
    }
}

/**
 * @brief 生成函数的 Itanium 链接名。
 *
 * 算法：
 * 1. 以 "_Z" 开头，并从 namespaces 取 fn.namespace_id 对应的节点；查不到返回
 *    invalid_argument。
 * 2. 全局命名空间函数直接追加源名字；否则追加 'N'，递归追加从根到叶的非全局
 *    命名空间名字，再追加函数名，最后追加 'E'。
 * 3. params 为空时追加 'v' 并返回；否则按顺序对每个形参调用 append_type。
 * 非模板函数的返回类型不参与修饰。
 *
 * @param fn 函数声明；读取 name 和 namespace_id。
 * @param namespaces 命名空间表。
 * @param types 类型表。
 * @param params 按声明顺序的形参类型；空表示无参数。
 * @return 成功返回完整链接名；命名空间缺失返回 invalid_argument，形参编码失败
 *         返回 operation_not_supported（来自 append_type）。
 * @pre fn.namespace_id 在 namespaces 中；params 与函数形参表一致。
 * @post 不修改输入；成功时返回的字符串不与输入共享存储。
 * @par Complexity O(名字总长度 + 形参数量 + 指针层数)。
 * @warning 没有替换压缩：重复的指针形参类型会完整展开，而 GCC/Clang 常使用
 *          `S_` 替换，因此生成的名字可能与它们不兼容（例如 GCC 对
 *          void f(int*, int*) 生成 `_Z1fPiS_`，本实现生成 `_Z1fPiPi`）。
 *          匿名命名空间当前被静默跳过，可能与外层同名符号冲突。
 * @see append_type
 */
CodeResult<std::string> mangle_function(
    const FunctionDecl& fn,
    const NamespaceTable& namespaces,
    const TypeTable& types,
    std::span<const TypeId> params
) {
    // Itanium 函数编码以 _Z 开头，后接名字和 bare-function-type。
    std::string str = "_Z";
    const NamespaceDecl* decl = namespaces.get(fn.namespace_id);
    if (decl == nullptr) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    // 非全局名字包在 N...E 中；全局名字不加包裹。
    if (!decl->is_global()) {
        str.push_back('N');
        append_namespace(str, namespaces, fn.namespace_id);
    }
    append_source_name(str, fn.name);

    if (!decl->is_global()) {
        str.push_back('E');
    }

    // 非模板函数的空形参表编码为 v；返回类型不参与修饰。
    
    if (params.empty()) {
        str.append("v");
        return CodeResult<std::string>::Ok(std::move(str));
    }

    // bare-function-type：按声明顺序拼接各形参类型的编码。
    for (const auto& param : params) {
        TRY_VOID(append_type(str, types, param));
    }

    return CodeResult<std::string>::Ok(std::move(str));
}