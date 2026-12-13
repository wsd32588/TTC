#pragma once

#include "lexer/token.hpp"

#include <cstdint>

enum class ExprKind : std::uint8_t{
    Integer,
    Binary,
    Unary,
};

struct Expr {
    ExprKind kind;

    std::int64_t integer_value = 0;

    TokenKind op = TokenKind::Invalid;
    Expr* lhs = nullptr;
    Expr* rhs = nullptr;
};
