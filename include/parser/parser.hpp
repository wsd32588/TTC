#pragma once

#include "arena.hpp"
#include "source_file.hpp"
#include "preprocessor/preprocessor.hpp"
#include "result.hpp"

struct Expr;
struct Stmt;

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

private:
    void advance() {current_token_ =  preprocessor_.next_token();}
    Expr* expr() noexcept;
    CodeResult<Stmt*> return_stmt() noexcept;
    CodeResult<Expr*> primary() noexcept;
    CodeResult<Expr*> unary() noexcept;
    CodeResult<void> dump_expr(const Expr* root);
    Expr* multiplicative() noexcept;
    CodeResult<void> dump_expr(
        const Expr* root,
        DumpFormat format,
        std::ostream& out
    ) noexcept;
    CodeResult<std::int64_t> stack_eval(const Expr* root,std::pmr::memory_resource* scratch = std::pmr::get_default_resource()) noexcept;
    PPToken current_token_{TokenKind::Invalid};
    Arena arena_{};
    Preprocessor preprocessor_;
};