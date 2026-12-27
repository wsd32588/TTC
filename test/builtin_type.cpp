#include "ast/builtin_type.hpp"
#include "ast/type.hpp"
#include "abi/mangle.hpp"
#include "ir/dump.hpp"
#include "ir/ir_module.hpp"
#include "platform/target.hpp"
#include "platform/type_info.hpp"

#include <cstdint>
#include <iostream>
#include <iterator>
#include <sstream>
#include <utility>

// 保持已有编号，并用独立的预期值检查名称表和枚举是否对齐。
static_assert(ast::int_type == TypeId{0});
static_assert(ast::void_type == TypeId{1});
static_assert(ast::type_spelling(ast::int_type) == "int");
static_assert(ast::type_spelling(ast::void_type) == "void");
static_assert(ast::type_spelling(ast::char_type) == "char");
static_assert(ast::type_spelling(ast::float_type) == "float");
static_assert(ast::type_spelling(ast::double_type) == "double");
static_assert(ast::type_spelling(ast::unsigned_long_long_type) == "unsigned long long");
static_assert(ast::is_builtin_type(platform::size_type));
static_assert(ast::is_builtin_type(platform::ptrdiff_type));
static_assert(platform::size_type != platform::ptrdiff_type);
static_assert(platform::pointer_bits == platform::pointer_size * platform::bits_per_byte);

// 无后缀十进制字面量按目标平台的 int、long、long long 顺序选型。
static_assert(decimal_literal_type(std::int64_t{3}) == ast::int_type);
constexpr auto int_bits = type_info(ast::int_type)->size * platform::bits_per_byte;
constexpr auto long_bits = type_info(ast::long_type)->size * platform::bits_per_byte;
static_assert(int_bits != 32 || decimal_literal_type(std::int64_t{2147483647}) == ast::int_type);
static_assert(int_bits != 32 || decimal_literal_type(std::int64_t{2147483648}) ==
    (long_bits > 32 ? ast::long_type : ast::long_long_type));

// 用 TypeId 索引布局表时，每行必须与内置类型清单一一对应。
constexpr ast::BuiltinType layout_order[] = {
#define TTC_TARGET_LAYOUT(bits, ptr_size, ptr_align)
#define TTC_TYPE_LAYOUT(Name, size, alignment, sign) ast::BuiltinType::Name,
#include "platform/target_layout.def"
#undef TTC_TYPE_LAYOUT
#undef TTC_TARGET_LAYOUT
};
static_assert(std::size(layout_order) == std::size(ast::kBuiltinTypeNames));
static_assert([] {
    for (std::size_t i = 0; i < std::size(layout_order); ++i) {
        if (static_cast<std::size_t>(layout_order[i]) != i) return false;
    }
    return true;
}());

constexpr TypeId past_end{std::size(ast::kBuiltinTypeNames)};
static_assert(!ast::is_builtin_type(past_end));
static_assert(!ast::is_builtin_type(TypeId{}));
static_assert(ast::type_spelling(past_end) == "<invalid-type>");
static_assert(ast::type_spelling(TypeId{}) == "<invalid-type>");

int main() {
    // 顺序与 builtin_type.def 保持一致，独立核对每个 Itanium 类型编码。
    TypeTable types;
    std::string encoding;
    for (std::uint32_t i = 0; i < ast::builtin_type_count; ++i) {
        if (!append_type(encoding, types, TypeId{i})) return 1;
    }
    if (encoding != "ivcfdahstjlmxy") {
        std::cerr << "Unexpected built-in ABI encoding: " << encoding << '\n';
        return 1;
    }
    // 直接构造 IR 签名，独立于 Parser 目前支持的声明语法。
    IRFunction fn;
    const TypeId params[] = {ast::char_type, ast::float_type, ast::double_type};
    fn.set_signature("inspect", ast::void_type, params);
    if (!fn.append(IROpcode::RetNoValue).valid()) return 1;

    IRModule module;
    module.add_function(std::move(fn));
    std::ostringstream out;
    dump_ir(module, out);
    if (out.view() != "void inspect(char, float, double) {\nret_void\n}\n") {
        std::cerr << "Unexpected built-in type spelling in IR:\n" << out.view();
        return 1;
    }
    return 0;
}
