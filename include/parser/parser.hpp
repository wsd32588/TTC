#pragma once

#include "arena.hpp"
#include "ast/func.hpp"
#include "source_file.hpp"
#include "preprocessor/preprocessor.hpp"
#include "units/translation.hpp"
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
    explicit Parser(FileTable& files, TranslationUnit& unit)
        : preprocessor_(arena_, files), unit_(unit) {}

    bool open_main_file(std::string_view path) {
        if (!preprocessor_.open_main_file(path)) {
            return false;
        }
        advance();
        return true;
    }

    [[nodiscard]] const PPToken& current_token() const noexcept { return current_token_; }

    CodeResult<ExprId> expr() noexcept;
    CodeResult<StmtId> stmt(TypeId return_type = ast::int_type) noexcept;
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
    CodeResult<StmtId> return_stmt(TypeId return_type) noexcept;
    CodeResult<StmtId> expression_stmt() noexcept;
    CodeResult<StmtId> compound_stmt(TypeId return_type) noexcept;

    Arena arena_{};
    Preprocessor preprocessor_;
    PPToken current_token_{TokenKind::Invalid};
    TranslationUnit& unit_;
};
