#include "sema/type_view.hpp"

#include "ast/builtin_type.hpp"
#include "platform/type_info.hpp"

#include <cstdint>
#include <iterator>
#include <string_view>
#include <type_traits>

// 语言属性来自内置类型清单，大小、对齐和符号性来自目标平台。
static_assert(sizeof(types::TypeView) == sizeof(TypeId));
static_assert(std::is_same_v<decltype(types::reflect(ast::int_type)), types::TypeView>);

constexpr bool matches(TypeId id, std::string_view name, unsigned rank) {
    const auto view = types::reflect(id);
    const auto* layout = type_info(id);
    return layout && view.valid() && view.id() == id && view.name() == name &&
           view.rank() == rank && view.is_integer() == (rank != 0) &&
           view.size() == layout->size && view.alignment() == layout->alignment &&
           view.is_signed() == (layout->signedness == Signedness::Signed);
}

#define BUILTIN_TYPE(Name, id, spelling, rank) \
    static_assert(matches(ast::id, #spelling, rank), #Name);
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE

// void 是有效类型。无效编号和刚好越过表尾的编号都不能访问布局表。
static_assert(types::reflect(ast::void_type).valid());
constexpr bool is_invalid(TypeId id) {
    const auto view = types::reflect(id);
    return !view.valid() && view.name() == "<invalid-type>" &&
           view.size() == 0 && view.alignment() == 0 && view.rank() == 0 &&
           !view.is_integer() && !view.is_signed();
}
static_assert(is_invalid(TypeId{}));
static_assert(is_invalid(TypeId{std::size(ast::kBuiltinTypeNames)}));

int main() {}
