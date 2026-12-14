#pragma once

#include "ast/id.hpp"

enum class StmtKind {
    Return,
    Expression,
};

struct Stmt {
    StmtKind kind;
    ExprId expr{};
};
