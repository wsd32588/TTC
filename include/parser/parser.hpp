#pragma once

#include "arena.hpp"
#include "ast/expr.hpp"
#include "ast/func.hpp"
#include "ast/stmt.hpp"
#include "source_file.hpp"
#include "preprocessor/preprocessor.hpp"
#include "result.hpp"

#include <iosfwd>
#include <string_view>
#include <vector>

enum class DumpFormat : std::uint8_t {
    Prefix,
    Infix,
    Postfix,
    SExpr,
};

class Parser {
public:
    explicit Parser(FileTable& files)
        : preprocessor_(arena_, files) {}

    bool open_main_file(std::string_view path) {
        if (!preprocessor_.open_main_file(path)) {
            return false;
        }
        advance();
        return true;
    }

    [[nodiscard]] ExprTable& expressions() noexcept { return expressions_; }
    [[nodiscard]] const ExprTable& expressions() const noexcept { return expressions_; }
    [[nodiscard]] StmtTable& statement() noexcept { return statement_; }
    [[nodiscard]] const StmtTable& statement() const noexcept { return statement_; }
    [[nodiscard]] const FuncTable& functions() const noexcept { return functions_; }
    [[nodiscard]] const PPToken& current_token() const noexcept { return current_token_; }

    CodeResult<ExprId> expr() noexcept;
    CodeResult<StmtId> stmt() noexcept;
    CodeResult<FuncDeclId> function_definition() noexcept;

    CodeResult<void> dump_expr(ExprId root, DumpFormat format, std::ostream& out) const;

private:
    void advance() { current_token_ = preprocessor_.next_token(); }
    bool consume(TokenKind kind) {
        if (current_token_.kind != kind) return false;
        advance();
        return true;
    }
    CodeResult<std::string_view> identifier() noexcept;
    CodeResult<std::vector<Param>> parameter_list() noexcept;
    CodeResult<ExprId> primary() noexcept;
    CodeResult<ExprId> unary() noexcept;
    CodeResult<ExprId> multiplicative() noexcept;
    CodeResult<StmtId> return_stmt() noexcept;
    CodeResult<StmtId> expression_stmt() noexcept;
    CodeResult<StmtId> compound_stmt() noexcept;

    Arena arena_{};
    Preprocessor preprocessor_;
    PPToken current_token_{TokenKind::Invalid};
    StmtTable statement_{};
    ExprTable expressions_;
    FuncTable functions_;
};
