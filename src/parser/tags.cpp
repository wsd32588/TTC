#include "parser/parser.hpp"
#include "parser/parser_error.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

const Parser::Enumerator* Parser::enumerator(std::string_view name) const noexcept {
    for (const auto& item : enumerators_) {
        if (item.name == name) return &item;
    }
    return nullptr;
}

/**
 * @brief 解析 C 文件作用域的标签定义，标签与普通标识符分别查找。
 * @par Grammar
 * @code
 * struct identifier '{' (int identifier ';')+ '}' ';'
 * enum identifier '{' enumerator (',' enumerator)* ','? '}' ';'
 * enumerator: identifier ('=' ('+' | '-')? decimal-integer)?
 * @endcode
 * @post 成功消费结束分号。枚举常量作为 int 参与表达式，标签留在类型表中。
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
 * @brief 局部结构体在绑定时拆为独立的 int 声明，字段通过对象编号查找。
 * @pre 已消费 struct 和有效标签，当前 token 为对象名。
 * @post 生成声明组，沿用现有 DeclRef 和 SlotId。未提供初始化器时不做隐式清零。
 * @warning 只支持不取地址的局部对象，不能将字段槽位当成 C ABI 的内存布局。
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
