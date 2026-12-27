#pragma once

#include "ast/expr.hpp"
#include "ast/func.hpp"
#include "ast/stmt.hpp"
#include "ast/var.hpp"
#include "ast/type.hpp"
#include "ast/namespace.hpp"
#include "lib/language.hpp"
#include <memory_resource>

// 三张表一起存活，节点编号只在所属的翻译单元中有效。
struct TranslationUnit {
    Language language = Language::C;

    FuncTable functions;
    StmtTable statements;
    ExprTable expressions;
    VarDeclTable variables;
    TypeTable types;
    NamespaceTable namespaces;

    explicit TranslationUnit(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    )
        :
        functions(mr),
        statements(mr),
        expressions(mr),
        variables(mr),
        types(mr),
        namespaces(mr){}
    };
