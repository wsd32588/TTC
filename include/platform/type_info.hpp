#pragma once
#include "ast/id.hpp"
#include "platform/target.hpp"
#include "lib/ascii.hpp"
#include <bit>
#include <cstddef>
#include <iterator>
#include <cstddef>
#include <type_traits>

enum class Signedness : std::uint8_t {
    None,
    Signed,
    Unsigned,
};

struct TypeInfo {
    std::size_t size;
    std::size_t alignment;
    Signedness signedness;
};

inline constexpr TypeInfo kTypeInfo[] = {
#define TTC_TARGET_LAYOUT(bits, ptr_size, ptr_align)
#define TTC_TYPE_LAYOUT(Name, Size, Align, Sign) \
    TypeInfo{Size, Align, Signedness::Sign},
#include "platform/target_layout.def"
#undef TTC_TYPE_LAYOUT
#undef TTC_TARGET_LAYOUT
};

constexpr const TypeInfo* type_info(TypeId id) noexcept {
    if (id.index >= std::size(kTypeInfo)) {
        return nullptr;
    }

    return &kTypeInfo[id.index];
}

// 计算有符号整数位宽
template <std::signed_integral T>
constexpr std::size_t signed_magnitude_bits(T value) noexcept {
    using U = std::make_unsigned_t<T>;
    U u = static_cast<U>(value);
    if (value < 0) {
        u = ~u;
    }
    return static_cast<std::size_t>(std::bit_width(u));
}

// 从列表中找出最适配大小
template<TypeId... Ids>
constexpr TypeId first_fitting_integer(
    std::uint64_t value
) noexcept {
    static_assert(
        ((type_info(Ids)->signedness != Signedness::None) && ...)
    );

    constexpr TypeId candidates[]{Ids...};
    const auto bits = static_cast<std::size_t>(
        std::bit_width(value)
    );

    for (TypeId id : candidates) {
        const auto& info = *type_info(id);
        const auto sign = info.signedness == Signedness::Signed ? 1u : 0u;

        if (bits + sign <= info.size * platform::bits_per_byte)
            return id;
    }

    return {};
}

template<TypeId... Ids>
constexpr TypeId first_fitting_integer(
    std::int64_t value
) noexcept {
    static_assert(
        ((type_info(Ids)->signedness != Signedness::None) && ...)
    );

    constexpr TypeId candidates[]{Ids...};
    const auto bits = static_cast<std::size_t>(
        signed_magnitude_bits(value)
    );

    for (TypeId id : candidates) {
        const auto& info = *type_info(id);
        const auto sign = info.signedness == Signedness::Signed ? 1u : 0u;

        if (bits + sign <= info.size * platform::bits_per_byte)
            return id;
    }

    return {};
}

constexpr TypeId decimal_literal_type(
    std::uint64_t value,
    std::string_view suffix = {}
) noexcept {
    if (suffix.find("lL") != std::string_view::npos ||
        suffix.find("Ll") != std::string_view::npos) {
        return {};
    }
    if (suffix.empty()) {
        return first_fitting_integer<
            ast::int_type,
            ast::long_type,
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "u")){
        return first_fitting_integer<
            ast::unsigned_int_type,
            ast::unsigned_long_type,
            ast::unsigned_long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "l")){
        return first_fitting_integer<
            ast::long_type,
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ul") ||
        ascii::iequals(suffix, "lu")){
        return first_fitting_integer<
            ast::unsigned_long_type,
            ast::unsigned_long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ll")){
        return first_fitting_integer<
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ull") ||
        ascii::iequals(suffix, "llu")) {
        return first_fitting_integer<
            ast::unsigned_long_long_type
        >(value);
    }

    return {};
}