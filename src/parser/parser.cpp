#include "parser/parser.hpp"
#include "ast/stmt.hpp"
#include "ast/order.hpp"
#include "result.hpp"
#include "parser/parser_error.hpp"
#include "eval/evaluator.hpp"
#include <charconv>
#include <optional>
#include <iostream>
#include <memory_resource>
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
            .kind = ExprKind::Integer,
            .integer_value = *value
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
                    .kind = ExprKind::Unary,
                    .op = op,
                    .rhs = rhs,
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
            .kind = ExprKind::Binary,
            .op = op,
            .lhs = lhs,
            .rhs = rhs,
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
            .kind = ExprKind::Binary,
            .op = op,
            .lhs = lhs,
            .rhs = rhs,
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

struct EvalFrame {
    const Expr* node = nullptr;
    bool operands_ready = false;
};

CodeResult<std::int64_t> Parser::stack_eval(
    const Expr* root,
    std::pmr::memory_resource* scratch) noexcept {
    if (root == nullptr) {
        return make_error_code(EvalError::NullNode);
    }

    std::pmr::vector<EvalFrame> work_stack{scratch};
    std::pmr::vector<std::int64_t> val_stack{scratch};
    work_stack.reserve(64);
    val_stack.reserve(64);

    work_stack.push_back(EvalFrame{.node = root, .operands_ready = false});

    while (!work_stack.empty()) {
        EvalFrame& top = work_stack.back();

        // 首次访问节点，展开子树
        if (!top.operands_ready) {
            const Expr* node = top.node;

            if (node->kind == ExprKind::Integer) {
                val_stack.push_back(node->integer_value);
                work_stack.pop_back();
                continue;
            }

            if (node->kind == ExprKind::Unary) {
                if (node->rhs == nullptr) {
                    return make_error_code(EvalError::NullNode);
                }
                top.operands_ready = true; // 必须在 push_back 扩容前修改 top
                work_stack.push_back(EvalFrame{.node = node->rhs, .operands_ready = false});
                continue;
            }

            if (node->kind == ExprKind::Binary) {
                if (node->lhs == nullptr || node->rhs == nullptr) {
                    return make_error_code(EvalError::NullNode);
                }
                top.operands_ready = true;
                // 先压 rhs 再压 lhs，确保 lhs 先出栈求值
                work_stack.push_back(EvalFrame{.node = node->rhs, .operands_ready = false});
                work_stack.push_back(EvalFrame{.node = node->lhs, .operands_ready = false});
                continue;
            }

            return make_error_code(EvalError::InvalidOperator);
        }

        // 阶段二：子节点已就绪，弹出操作数执行归约
        const Expr* node = top.node;
        work_stack.pop_back();

        if (node->kind == ExprKind::Unary) {
            const std::int64_t rhs = val_stack.back();
            val_stack.pop_back();

            std::int64_t res = 0;
            switch (node->op) {
                case TokenKind::Plus:
                    res = rhs;
                    break;
                case TokenKind::Minus:
                    res = TRY(eval::neg(rhs));
                    break;
                case TokenKind::Tilde:
                    res = ~rhs;
                    break;
                case TokenKind::Bang:
                    res = (rhs == 0) ? 1 : 0;
                    break;
                default:
                    return make_error_code(EvalError::InvalidOperator);
            }
            val_stack.push_back(res);
        } else {
            // 栈顶是后算完的 rhs，次栈顶是先算完的 lhs
            const std::int64_t rhs = val_stack.back();
            val_stack.pop_back();
            const std::int64_t lhs = val_stack.back();
            val_stack.pop_back();

            std::int64_t res = 0;
            switch (node->op) {
                case TokenKind::Plus:
                    res = TRY(eval::add(lhs, rhs));
                    break;
                case TokenKind::Minus:
                   res = TRY(eval::sub(lhs, rhs));
                   break;
                case TokenKind::Star:
                    res = TRY(eval::mul(lhs, rhs));
                    break;
                case TokenKind::Slash:
                    res = TRY(eval::div(lhs, rhs));
                    break;
                case TokenKind::Modulo:
                    res = TRY(eval::mod(lhs, rhs));
                    break;
                default:
                    return make_error_code(EvalError::InvalidOperator);
            }
            val_stack.push_back(res);
        }
    }

    return CodeResult<std::int64_t>::Ok(val_stack.back());
}