#include "abi/mangle.hpp"
#include "ast/namespace.hpp"
#include "ast/type.hpp"

#include <string>

namespace {
void append_source_name(
    std::string &out,
    std::string_view name
) {
    if (name.empty()) {
        return;
    }

    std::string length = std::to_string(name.size());
    out.append(length);
    out.append(name);
}

void append_namespace(
    std::string &out,
    const NamespaceTable &namespaces,
    NamespaceId id
) {
    if (!id.valid()) {
        return;
    }

    const auto* decl = namespaces.get(id);

    if (!decl || decl->is_global()) {
        return;
    }

    append_namespace(out, namespaces, decl->parent);
    append_source_name(out, decl->name);
}
} // namespace

CodeResult<void> append_type(
    std::string& out,
    const TypeTable& types,
    TypeId id
) {
    for (; !ast::is_builtin_type(id); ) {
        const Type* type = types.get(id);

        if (!type || type->kind != TypeKind::Pointer) {
            return std::make_error_code(
                std::errc::operation_not_supported);
        }

        out.push_back('P');
        id = type->base;
    }

    switch (id.index) {
#define ABI_TYPE(type, code) \
    case ast::type.index:    \
        out.push_back(code); \
        return CodeResult<void>::Ok();

#include "abi/itanium_type.def"
#undef ABI_TYPE

    default:
        return std::make_error_code(
            std::errc::operation_not_supported);
    }
}

CodeResult<std::string> mangle_function(
    const FunctionDecl& fn,
    const NamespaceTable& namespaces,
    const TypeTable& types,
    std::span<const TypeId> params
) {
    std::string str = "_Z";
    const NamespaceDecl* decl = namespaces.get(fn.namespace_id);
    if (decl == nullptr) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    if (!decl->is_global()) {
        str.push_back('N');
        append_namespace(str, namespaces, fn.namespace_id);
    }
    append_source_name(str, fn.name);

    if (!decl->is_global()) {
        str.push_back('E');
    }

    
    if (params.empty()) {
        str.append("v");
        return CodeResult<std::string>::Ok(std::move(str));
    }

    for (const auto& param : params) {
        TRY_VOID(append_type(str, types, param));
    }

    return CodeResult<std::string>::Ok(std::move(str));
}