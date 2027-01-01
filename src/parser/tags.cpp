/**
 * @file tags.cpp
 * @brief Parser 的标签定义与局部 struct 声明实现：文件作用域 struct/enum、枚举常量和字段展开。
 *
 * tag_definition() 由 declaration() 在 C 模式顶层调用，把标签写入 TypeTable，并把
 * 枚举常量记入 Parser 的 enumerators_；record_local() 由 declaration_stmt() 对
 * 局部 struct 对象调用，把字段拆成 VarDecl 和 Declaration 语句。本文件不自行进入
 * 或恢复 Scope/命名空间；标签只在成功结束时写入 TypeTable，错误返回时已追加的
 * 枚举项和局部对象/字段变量不会回滚。
 */

#include "parser/parser.hpp"
#include "parser/parser_error.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

/// 在 Parser 的文件作用域枚举常量中按名字线性查找；未找到返回 nullptr。
const Parser::Enumerator* Parser::enumerator(std::string_view name) const noexcept {
    for (const auto& item : enumerators_) {
        if (item.name == name) return &item;
    }
    return nullptr;
}

/**
 * @brief 解析 C 文件作用域的 struct/enum 标签定义，标签与普通标识符分别查找。
 *
 * @par Grammar
 * @code
 * struct identifier '{' (int identifier ';')+ '}' ';'
 * enum identifier '{' enumerator (',' enumerator)* ','? '}' ';'
 * enumerator: identifier ('=' ('+' | '-')? decimal-integer)?
 * @endcode
 *
 * decimal-integer 是不带前导零的十进制整数；显式值可以在 int 范围内带 '+'/'-'。
 * struct 字段只能是 int，enum 至少有一个枚举项，二者都不接受空体；enum 允许尾随逗号。
 *
 * @pre current_token_ 为 KwStruct 或 KwEnum（由 declaration() 在 C 模式顶层分派）。
 * @post 成功时消费结束分号；struct/enum 标签连同 TypeKind 写入 TypeTable，enum 的
 *       枚举项追加到 Parser::enumerators_（不写入 TranslationUnit）。枚举常量在
 *       表达式中以 ast::int_type 的 Integer 节点出现；枚举对象类型默认 unsigned int，
 *       出现任一负值后改为 int。
 * @return 成功 Ok；缺 '{'（ExpectedLBrace）、struct 字段不是 int（ExpectedInt）、
 *         字段重名（DuplicateMember）、缺字段/末尾分号（ExpectedSemicolon）、
 *         标签重名（DuplicateTag）、enum 体缺 '}'（ExpectedRBrace）、枚举项重名或
 *         与函数名冲突（DuplicateName）、枚举值非法（InvalidEnumerator）或
 *         define_tag 失败（Invalid）时返回错误。
 * @par Algorithm
 * 消费 struct/enum 关键字和标签名，先检查标签重名；消费 '{' 后，struct 分支循环
 * 解析 int 字段并查重，enum 分支循环解析枚举项：每项查重，可选 '=' 后解析带符号
 * 的十进制整数（检查无前导零和 int 范围），缺省值从 0 起自增，任一项为负则把
 * 枚举对象的 base 改为 int。最后消费 '}'、';' 并调用 TypeTable::define_tag。
 * @note 标签定义与普通名字分别查找：标签只在 TypeTable 中查重；枚举常量与文件
 *       作用域函数名共用冲突检查，会与已有枚举常量及所有顶层函数名（不限命名空间）
 *       比较。C 的 struct/enum 共用一个标签空间。
 * @warning 只在全部解析成功后才调用 define_tag；失败时较早追加的枚举项仍留在
 *          enumerators_ 中，不会回滚。struct 字段仅支持 int，不支持指针、数组、
 *          嵌套 struct 或空 struct；enum 不支持空枚举、指定底层类型或作用域枚举。
 *          本函数不检查入口 token；若被非 KwStruct 的 token 直接调用，会把当前
 *          token 当作 enum 分支消费。
 */
CodeResult<void> Parser::tag_definition() noexcept {
    const bool record = current_token_.kind == TokenKind::KwStruct;
    advance();
    const auto name = TRY(identifier());
    if (unit_.types.find_tag(name)) return make_error_code(ParserError::DuplicateTag);
    if (!consume(TokenKind::LBrace)) return make_error_code(ParserError::ExpectedLBrace);

    std::vector<std::string_view> fields;
    Type type{record ? TypeKind::Record : TypeKind::Enum, {}};
    if (record) {
        do {
            if (!consume(TokenKind::KwInt)) return make_error_code(ParserError::ExpectedInt);
            const auto field = TRY(identifier());
            if (std::find(fields.begin(), fields.end(), field) != fields.end())
                return make_error_code(ParserError::DuplicateMember);
            fields.push_back(field);
            if (!consume(TokenKind::Semicolon)) return make_error_code(ParserError::ExpectedSemicolon);
        } while (current_token_.kind != TokenKind::RBrace);
    } else {
        // x86-64 SysV 的普通枚举对象默认使用 unsigned int，有负值时用 int。
        type.base = ast::unsigned_int_type;
        std::int64_t next = 0;
        do {
            const auto item = TRY(identifier());
            if (enumerator(item)) return make_error_code(ParserError::DuplicateName);
            for (const auto& fn : unit_.functions.top_level()) {
                if (fn.name == item) return make_error_code(ParserError::DuplicateName);
            }
            if (consume(TokenKind::Assign)) {
                const bool negative = consume(TokenKind::Minus);
                if (!negative) consume(TokenKind::Plus);
                const auto text = current_token_.text;
                if (current_token_.kind != TokenKind::Integer ||
                    (text.size() > 1 && text.front() == '0'))
                    return make_error_code(ParserError::InvalidEnumerator);
                const auto end = text.data() + text.size();
                auto [ptr, ec] = std::from_chars(text.data(), end, next);
                if (ec != std::errc{} || ptr != end)
                    return make_error_code(ParserError::InvalidEnumerator);
                if (negative) next = -next;
                advance();
            }
            if (!std::in_range<std::int32_t>(next))
                return make_error_code(ParserError::InvalidEnumerator);
            if (next < 0) type.base = ast::int_type;
            enumerators_.push_back({item, static_cast<int>(next)});
            ++next;
        } while (consume(TokenKind::Comma) && current_token_.kind != TokenKind::RBrace);
    }
    if (!consume(TokenKind::RBrace)) return make_error_code(ParserError::ExpectedRBrace);
    if (!consume(TokenKind::Semicolon)) return make_error_code(ParserError::ExpectedSemicolon);
    if (!unit_.types.define_tag(name, type, std::move(fields)))
        return make_error_code(ParserError::Invalid);
    return CodeResult<void>::Ok();
}

/**
 * @brief 将局部 struct 对象拆成独立 int 字段声明，字段通过对象编号查找。
 *
 * @par Grammar
 * @code
 * struct identifier identifier ('=' '{' record-initializer? '}')? ';'
 * record-initializer:
 *     value-expression ( ',' value-expression )* ','?
 * @endcode
 *
 * 入口前 declaration_stmt() 已消费 'struct' 和标签并确认标签是文件作用域的 Record。
 * 对象和每个字段分别追加 VarDecl（对象类型为 Record，字段类型为 int 且带所属对象），
 * 对象名绑定到当前 Scope；初始化值经 value_expr()，void 被拒绝。
 *
 * @pre 已消费 struct 和有效标签，当前 token 为对象名；当前已有 Scope mark。
 * @post 成功时消费到分号，并返回一个 Compound 声明组：每个字段一个 Declaration
 *       节点（initializer 无效或为字段值）。未提供初始化器时不做隐式清零；提供
 *       初始化器时，比初始化列表少给出的后续字段补 0，允许尾随逗号。字段名不在
 *       Scope 中，仍通过 unit_.variables.field(object, name) 查找。
 * @return 声明组 StmtId；缺对象名/初始化器（ExpectedIdentifier/ExpectedLBrace）、
 *         对象或字段创建失败（OutOfMemory）、对象名在当前作用域重复（DuplicateName）、
 *         初始化器缺逗号/字段过多/缺 '}'（InvalidInitializer）、缺分号
 *         （ExpectedSemicolon）或声明组合并失败（Invalid）时返回错误。
 * @par Algorithm
 * 1. 解析对象名，追加对象 VarDecl 和所有字段 VarDecl，并用 VarDeclTable::field
 *    按对象编号查找字段；把对象名绑定到 Scope。
 * 2. 若当前为 '=' 则要求 '{' 并逐个字段解析初始化值；遇到 '}' 即认为剩余字段补 0，
 *    否则调用 value_expr() 后要求 ',' 或 '}'。
 * 3. 消费 '}'、';'，为每个字段生成 Declaration 节点，再合并成一个 Compound 声明组。
 * @note 对象名在解析初始化器之前已绑定，因此初始化器中的 `a.x` 也能解析到自身；
 *       Parser 不检查初始化器类型、字段是否已初始化或字段值范围。
 * @warning 字段被拆成独立 int 变量，没有结构体整体布局、整体赋值或取地址；不支持
 *          嵌套 struct、指针字段、数组字段或 struct 参数/返回值，因此字段槽位不能
 *          当作 C ABI 的内存布局。失败时已追加的对象/字段 VarDecl 和 Scope 绑定
 *          不会立即回滚（绑定在包含它的 ScopeGuard 退出时恢复）。
 */
CodeResult<StmtId> Parser::record_local(const TagDecl& tag) noexcept {
    const auto name = TRY(identifier());
    const auto object = unit_.variables.add(name, tag.type, VarKind::Local);
    if (!object.valid() || !unit_.variables.add_fields(object, tag.fields))
        return make_error_code(ParserError::OutOfMemory);
    if (!scope_.bind(name, object)) return make_error_code(ParserError::DuplicateName);

    const bool initialized = consume(TokenKind::Assign);
    if (initialized && !consume(TokenKind::LBrace))
        return make_error_code(ParserError::ExpectedLBrace);

    std::vector<StmtId> members;
    for (auto field : tag.fields) {
        ExprId value{};
        if (initialized) {
            if (current_token_.kind == TokenKind::RBrace) {
                value = unit_.expressions.integer(0, ast::int_type);
                if (!value.valid()) return make_error_code(ParserError::OutOfMemory);
            } else {
                value = TRY(value_expr());
                if (!consume(TokenKind::Comma) && current_token_.kind != TokenKind::RBrace)
                    return make_error_code(ParserError::InvalidInitializer);
            }
        }
        const auto id = unit_.variables.field(object, field);
        members.push_back(unit_.statements.declaration(id, value));
    }
    if (initialized && !consume(TokenKind::RBrace))
        return make_error_code(ParserError::InvalidInitializer);
    if (!consume(TokenKind::Semicolon)) return make_error_code(ParserError::ExpectedSemicolon);
    const auto group = unit_.statements.compound(members);
    if (!group.valid()) return make_error_code(ParserError::Invalid);
    return CodeResult<StmtId>::Ok(group);
}
