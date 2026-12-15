#include "parser/parser.hpp"
#include "ast/order.hpp"
#include "parser/parser_error.hpp"

#include <charconv>
#include <ostream>

namespace {
CodeResult<ExprId> checked_id(ExprId id) noexcept {
    if (!id.valid()) return make_error_code(ParserError::OutOfMemory);
    return CodeResult<ExprId>::Ok(id);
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
    std::int64_t value = 0;
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value, 10);
    if (ec != std::errc{} || ptr != end) {
        return make_error_code(ParserError::ExpectedExpression);
    }
    advance();
    return checked_id(expressions_.integer(value));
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
        return checked_id(expressions_.unary(op, rhs));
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
        lhs = TRY(checked_id(expressions_.binary(op, lhs, rhs)));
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
        lhs = TRY(checked_id(expressions_.binary(op, lhs, rhs)));
    }
    return CodeResult<ExprId>::Ok(lhs);
}

CodeResult<StmtId> Parser::stmt() noexcept{
    switch (current_token_.kind) {
    case TokenKind::KwReturn:
        return return_stmt();

    case TokenKind::LBrace:
        return compound_stmt();

    default:
        return expression_stmt();
    }
}

CodeResult<StmtId> Parser::compound_stmt() noexcept {
    if (current_token_.kind != TokenKind::LBrace) {
        return make_error_code(ParserError::ExceptedLBarce);
    }
    advance();

    std::vector<StmtId> vec{};

    while (current_token_.kind != TokenKind::RBrace) {
        if (current_token_.kind == TokenKind::End) {
            return  make_error_code(ParserError::UnexpectedEnd);
        }

        const StmtId value = TRY(stmt());
        vec.push_back(value);    
    }
    advance();
    const StmtId res = statement_.compound(std::span<StmtId> {vec});
    if (!res.valid()) {
        return make_error_code(ParserError::Invalid);
    }
    return CodeResult<StmtId>::Ok(res);
}

CodeResult<StmtId> Parser::expression_stmt() noexcept {
    const ExprId value = TRY(expr());

    if (current_token_.kind != TokenKind::Semicolon) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    if (!value.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    advance();
    return CodeResult<StmtId>::Ok(statement_.expressions(value));
}

CodeResult<StmtId> Parser::return_stmt() noexcept {
    if (current_token_.kind != TokenKind::KwReturn) {
        return make_error_code(ParserError::ExpectedReturn);
    }
    advance();
    const ExprId value = TRY(expr());
    if (current_token_.kind != TokenKind::Semicolon) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }
    if (!value.valid()) {
        return make_error_code(ParserError::Invalid);
    }

    advance();
    return CodeResult<StmtId>::Ok(
        statement_.return_stmt(value)
    );
}

CodeResult<void> Parser::dump_expr(ExprId root, DumpFormat format, std::ostream& out) const {
    auto visitor = [&out](const Expr& node) {
        if (node.kind == ExprKind::Integer) {
            out << node.integer_value << ' ';
        } else {
            out << token_spelling(node.op) << ' ';
        }
    };

    auto visit = [&out](const Expr& node, VisitEvent event) {
        if (node.kind == ExprKind::Integer) {
            if (event == VisitEvent::Enter) out << node.integer_value;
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
        return traverse_ast<TraversalOrder::PreOrder>(expressions_, root, visitor);
    case DumpFormat::Infix:
        out << "InOrder: \n";
        return traverse_ast<TraversalOrder::InOrder>(expressions_, root, visitor);
    case DumpFormat::Postfix:
        out << "PostOrder: \n";
        return traverse_ast<TraversalOrder::PostOrder>(expressions_, root, visitor);
    case DumpFormat::SExpr:
        return traverse_ast<TraversalOrder::Events>(expressions_, root, visit);
    }
    return std::make_error_code(std::errc::invalid_argument);
}
