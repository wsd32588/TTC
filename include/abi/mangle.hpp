#pragma once
#include <string_view>

#include "ast/id.hpp"
#include "lib/result.hpp"
#include "ast/func.hpp"

class NamespaceTable;
class TypeTable;

CodeResult<void> append_type(
    std::string& out,
    const TypeTable& types,
    TypeId id
);

CodeResult<std::string> mangle_function(
    const FunctionDecl& fn,
    const NamespaceTable& namespaces,
    const TypeTable& types,
    std::span<const TypeId> params
);