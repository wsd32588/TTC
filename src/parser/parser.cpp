#include "parser/parser.hpp"
#include "ast/order.hpp"
#include "parser/parser_error.hpp"
#include "platform/type_info.hpp"
#include "sema/integer.hpp"

#include <charconv>
#include <ostream>
#include <utility>

namespace {
CodeResult<ExprId> checked_id(ExprId id) noexcept {
    if (!id.valid()) return make_error_code(ParserError::OutOfMemory);
    return CodeResult<ExprId>::Ok(id);
}

CodeResult<ExprId> make_arithmetic(
    ExprTable& table,
    TokenKind op,
    ExprId lhs,
    ExprId rhs
) noexcept {
    const TypeId type = sema::usual_arithmetic_conversion(
        table.type_of(lhs),
        table.type_of(rhs)
    );

    if (!type.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return checked_id(table.binary(op, lhs, rhs, type));
}
} // namespace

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

        const TypeId type = op == TokenKind::Bang
            ? ast::int_type
            : sema::integer_promotion(operand);

        return checked_id(unit_.expressions.unary(op, rhs, type));
    }
    default:
        return primary();
    }
}

CodeResult<ExprId> Parser::multiplicative() noexcept {
    ExprId lhs = TRY(unary());
    while (current_token_.kind == TokenKind::Star ||
           current_token_.kind == TokenKind::Slash ||
           current_token_.kind == TokenKind::Modulo) {
        const TokenKind op = current_token_.kind;
        advance();
        const ExprId rhs = TRY(unary());
        lhs = TRY(make_arithmetic(unit_.expressions, op, lhs, rhs));
    }
    return CodeResult<ExprId>::Ok(lhs);
}

CodeResult<ExprId> Parser::expr() noexcept {
    ExprId lhs = TRY(multiplicative());
    while (current_token_.kind == TokenKind::Plus ||
           current_token_.kind == TokenKind::Minus) {
        const TokenKind op = current_token_.kind;
        advance();
        const ExprId rhs = TRY(multiplicative());
        
        lhs = TRY(make_arithmetic(unit_.expressions, op, lhs, rhs));
    }
    return CodeResult<ExprId>::Ok(lhs);
}

CodeResult<std::string_view> Parser::identifier() noexcept {
    if (current_token_.kind != TokenKind::Identifier) {
        return make_error_code(ParserError::ExpectedIdentifier);
    }
    const auto name = current_token_.text;
    advance();
    return CodeResult<std::string_view>::Ok(name);
}

// 负责吃掉两侧括号。() 和 (void) 都得到空形参表。
CodeResult<std::vector<Param>> Parser::parameter_list() noexcept {
    if (!consume(TokenKind::LParen)) {
        return make_error_code(ParserError::ExpectedLParen);
    }

    if (consume(TokenKind::RParen)) {
        return CodeResult<std::vector<Param>>::Ok({});
    }

    std::vector<Param> params;
    if (!consume(TokenKind::KwVoid)) {
        do {
            if (!consume(TokenKind::KwInt)) {
                return make_error_code(ParserError::ExpectedInt);
            }
            const auto name = TRY(identifier());
            params.push_back(Param{.name = name, .type = ast::int_type});
        } while (consume(TokenKind::Comma));
    }

    if (!consume(TokenKind::RParen)) {
        return make_error_code(ParserError::ExpectedRParen);
    }
    return CodeResult<std::vector<Param>>::Ok(std::move(params));
}

// function_definition -> (int | void) identifier parameter_list compound_stmt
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
    if (name == "main" && return_type != ast::int_type) {
        return make_error_code(ParserError::MainMustReturnInt);
    }
    const auto params = TRY(parameter_list());
    // 函数体解析完成后才有 FuncDeclId。嵌套语句只需要知道返回类型。
    const StmtId body = TRY(compound_stmt(return_type));

    const FuncDeclId id = unit_.functions.add_function(name, return_type, params, body);
    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<FuncDeclId>::Ok(id);
}

CodeResult<StmtId> Parser::stmt(TypeId return_type) noexcept {
    switch (current_token_.kind) {
    case TokenKind::KwReturn:
        return return_stmt(return_type);

    case TokenKind::LBrace:
        return compound_stmt(return_type);

    default:
        return expression_stmt();
    }
}

CodeResult<StmtId> Parser::compound_stmt(TypeId return_type) noexcept {
    if (!consume(TokenKind::LBrace)) {
        return make_error_code(ParserError::ExpectedLBrace);
    }
    std::vector<StmtId> children;
    while (!consume(TokenKind::RBrace)) {
        if (current_token_.kind == TokenKind::End) {
            return make_error_code(ParserError::UnexpectedEnd);
        }
        children.push_back(TRY(stmt(return_type)));
    }
    const StmtId res = unit_.statements.compound(children);
    if (!res.valid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<StmtId>::Ok(res);
}

CodeResult<StmtId> Parser::expression_stmt() noexcept {
    const ExprId value = TRY(expr());
    if (!consume(TokenKind::Semicolon)) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    const StmtId id = unit_.statements.expressions(value);
    if (!id.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    return CodeResult<StmtId>::Ok(id);
}

CodeResult<StmtId> Parser::return_stmt(TypeId return_type) noexcept {
    if (!consume(TokenKind::KwReturn)) {
        return make_error_code(ParserError::ExpectedReturn);
    }
    // return; 没有表达式，保留默认的无效 ExprId。
    ExprId value{};
    if (return_type != ast::void_type) {
        value = TRY(expr());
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

CodeResult<void> Parser::dump_expr(ExprId root, DumpFormat format, std::ostream& out) const {
    auto visitor = [&out](const Expr& node) {
        if (node.kind == ExprKind::Integer) {
            out << static_cast<std::int64_t>(node.integer_value) << ' ';
        } else {
            out << token_spelling(node.op) << ' ';
        }
    };

    auto visit = [&out](const Expr& node, VisitEvent event) {
        if (node.kind == ExprKind::Integer) {
            if (event == VisitEvent::Enter) {
                out << static_cast<std::int64_t>(node.integer_value);
            }
            return;
        }
        switch (event) {
        case VisitEvent::Enter:
            out << '(' << token_spelling(node.op) << ' ';
            break;
        case VisitEvent::Between:
            if (node.kind == ExprKind::Binary) out << ' ';
            break;
        case VisitEvent::Leave:
            out << ')';
            break;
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
