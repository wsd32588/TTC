#include "parser/parser.hpp"
#include "ast/stmt.hpp"
#include "ast/order.hpp"
#include "result.hpp"
#include "parser/parser_error.hpp"

#include <charconv>
#include <optional>
#include <iostream>

std::optional<std::int64_t> to_number(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }

    std::int64_t value = 0;
    const char* begin = text.data();
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, 10);

    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

CodeResult<Expr*> Parser::primary() noexcept {
    if (current_token_.kind == TokenKind::LParen) {
        advance();

        Expr* inner = TRY_PTR(
            expr(),
            make_error_code(ParserError::ExpectedExpression)
        );

        if (current_token_.kind != TokenKind::RParen) {
            return make_error_code(ParserError::ExpectedRParen);
        }
        advance();

        return CodeResult<Expr*>::Ok(inner);
    }
    const auto value = to_number(current_token_.text);
    if (!value) {
        return make_error_code(ParserError::ExpectedReturn);
    }

    advance();
    return CodeResult<Expr*>::Ok(
        arena_.make<Expr>(Expr{
            .integer_value = *value,
            .kind = ExprKind::Integer,
        })
    );
}

CodeResult<Expr*> Parser::unary() noexcept {
    switch (current_token_.kind) {
        case TokenKind::Plus:
        case TokenKind::Minus:
        case TokenKind::Bang:
        case TokenKind::Tilde: {
            const TokenKind op = current_token_.kind;
            advance(); // 消费一元前缀运算符

            // 递归调用 unary() 而非 primary()，天然支持 -!x、--x 等连续前缀组合
            Expr* rhs = TRY(unary());

            Expr* node = TRY_PTR(
                arena_.make<Expr>(Expr{
                    .rhs = rhs,
                    .kind = ExprKind::Unary,
                    .op = op,
                }), 
                make_error_code(ParserError::OutOfMemory)
            );

            return CodeResult<Expr*>::Ok(node);
        }

        default:
            return primary();
    }
}
Expr* Parser::multiplicative() noexcept {
    Expr* lhs = unary().value();
    if (lhs == nullptr) {
        return nullptr;
    }

    while (current_token_.kind == TokenKind::Star ||
           current_token_.kind == TokenKind::Slash ||
            current_token_.kind == TokenKind::Modulo) {
        const TokenKind op = current_token_.kind;
        advance();

        Expr* rhs = unary().value();
        if (rhs == nullptr) {
            return nullptr;
        }

        lhs = arena_.make<Expr>(Expr{
            .lhs = lhs,
            .rhs = rhs,
            .kind = ExprKind::Binary,
            .op = op,
        });
    }

    return lhs;
}

Expr* Parser::expr() noexcept {
    Expr* lhs = multiplicative();
    if (lhs == nullptr) {
        return nullptr;
    }

    while (current_token_.kind == TokenKind::Plus ||
           current_token_.kind == TokenKind::Minus) {
        const TokenKind op = current_token_.kind;
        advance();  // 消费加减号

        Expr* rhs = multiplicative();
        if (rhs == nullptr) {
            return nullptr;
        }

        lhs = arena_.make<Expr>(Expr{
            .lhs = lhs,
            .rhs = rhs,
            .kind = ExprKind::Binary,
            .op = op,
        });
           }

    return lhs;
}

CodeResult<Stmt*> Parser::return_stmt() noexcept{
    if (current_token_.kind != TokenKind::KwReturn) {
        return make_error_code(ParserError::ExpectedReturn);
    }
    advance(); // 消费return

    Expr* value = TRY_PTR(
        expr(),
        make_error_code(ParserError::ExpectedExpression)
    );

    if (current_token_.kind != TokenKind::Semicolon) {
        return make_error_code(ParserError::ExpectedSemicolon);
    }

    advance();
    return CodeResult<Stmt*>::Ok(
        arena_.make<Stmt>(Stmt{
            .kind = StmtKind::Return,
            .expr = value,
        })
    );
}

CodeResult<void> Parser::dump_expr(
    const Expr* root,
    DumpFormat format,
    std::ostream& out
)noexcept {
    std::function<void(const Expr*)> visitor;
    visitor = [&out](const Expr* node) {
        if (node->kind == ExprKind::Integer) {
            out << node->integer_value << ' ';
        } else {
            out << token_spelling(node->op) << ' ';
        }
    };

    auto visit = [&out](const Expr* node, VisitEvent event) {
        if (node->kind == ExprKind::Integer) {
            if (event == VisitEvent::Enter) {
                out << node->integer_value;
            }
            return;
        }

        switch (event) {
            case VisitEvent::Enter:
                out << '(' << token_spelling(node->op) << ' ';
                break;

            case VisitEvent::Between:
                if (node->kind == ExprKind::Binary) {
                    out << ' ';
                }
                break;

            case VisitEvent::Leave:
                out << ')';
                break;
        }
    };

    switch (format) {
    case DumpFormat::Prefix:
        out << "PreOrder: \n";
        traverse_ast<TraversalOrder::PreOrder>(
            root,
            visitor
        ).value();
        break;
    case DumpFormat::Infix:
        out << "InOrder: \n";
        traverse_ast<TraversalOrder::InOrder>(
            root,
            visitor
        ).value();
        break;
    case DumpFormat::Postfix:
        out << "PostOrder: \n";
        traverse_ast<TraversalOrder::PostOrder>(
            root,
            visitor
        ).value();
        break;
    case DumpFormat::SExpr:
        return traverse_ast<TraversalOrder::Events>(
            root,
            visit
        );
    default:
        out << "Event: \n";
        traverse_ast<TraversalOrder::Events>(
            root,
            visit
        ).value();
        break;
    }

    return CodeResult<void>::Ok();
}
