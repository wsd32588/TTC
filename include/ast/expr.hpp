#pragma once

#include "lexer/token.hpp"

#include <cstdint>

enum class ExprKind : std::uint8_t{
    Integer,
    Binary,
    Unary,
};

struct Expr {
    std::int64_t integer_value = 0;
    Expr* lhs = nullptr;
    Expr* rhs = nullptr;
    ExprKind kind;
    TokenKind op = TokenKind::Invalid;
};
