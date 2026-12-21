#include "sema/integer.hpp"

#include <iostream>

using sema::builtin_type_rank;
using sema::integer_promotion;

// 类型编号按登记顺序分配。整数等级由 C 语言规则决定，同宽也可以有不同等级。
static_assert(builtin_type_rank(ast::char_type) < builtin_type_rank(ast::short_type));
static_assert(builtin_type_rank(ast::short_type) < builtin_type_rank(ast::int_type));
static_assert(builtin_type_rank(ast::int_type) < builtin_type_rank(ast::long_type));
static_assert(builtin_type_rank(ast::long_type) < builtin_type_rank(ast::long_long_type));
static_assert(builtin_type_rank(ast::unsigned_int_type) == builtin_type_rank(ast::int_type));
static_assert(!integer_promotion(TypeId{}).valid());
static_assert(!integer_promotion(ast::void_type).valid());
static_assert(!integer_promotion(ast::float_type).valid());

int main() {
    // 无符号窄整数的整个值域能放入 int 时才提升为 int。
    const auto promoted_unsigned = [](TypeId type) {
        return type_info(type)->size < type_info(ast::int_type)->size
            ? ast::int_type : ast::unsigned_int_type;
    };
    const auto char_type = type_info(ast::char_type)->signedness == Signedness::Signed
        ? ast::int_type : promoted_unsigned(ast::char_type);
    struct Case { TypeId input, expected; };
    const Case cases[] = {
        {ast::char_type, char_type},
        {ast::signed_char_type, ast::int_type},
        {ast::unsigned_char_type, promoted_unsigned(ast::unsigned_char_type)},
        {ast::short_type, ast::int_type},
        {ast::unsigned_short_type, promoted_unsigned(ast::unsigned_short_type)},
        {ast::int_type, ast::int_type},
        {ast::unsigned_int_type, ast::unsigned_int_type},
        {ast::long_type, ast::long_type},
        {ast::unsigned_long_type, ast::unsigned_long_type},
        {ast::long_long_type, ast::long_long_type},
        {ast::unsigned_long_long_type, ast::unsigned_long_long_type},
    };
    for (const auto& [input, expected] : cases) {
        const auto result = integer_promotion(input);
        if (result == expected) continue;
        std::cerr << "Promotion of " << ast::type_spelling(input)
                  << " gave " << ast::type_spelling(result)
                  << ", expected " << ast::type_spelling(expected) << '\n';
        return 1;
    }
}
