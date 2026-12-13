#pragma once

#include "ast/expr.hpp"

enum class StmtKind {
    Return,
    Expression,
};

struct Stmt {
    StmtKind kind;
    Expr* expr = nullptr;
};