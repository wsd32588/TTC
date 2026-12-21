#pragma once
#include "ast/id.hpp"
#include "ast/builtin_type.hpp"
#include "platform/type_info.hpp"

#include <string_view>

constexpr unsigned builtin_type_rank(TypeId type) noexcept {
    switch (type.index) {
#define BUILTIN_TYPE(Name, id, spelling, rank) \
        case ast::id.index: return rank;
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
        default:
            return 0;
    }
}

namespace types {

template<typename T>
struct TypeOf;

#define BUILTIN_TYPE(Name, id, T, rank)              \
    template<> struct TypeOf<T> {                    \
        static constexpr TypeId value = ast::id;     \
    };
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE

template<typename T>
inline constexpr TypeId id_of = TypeOf<T>::value;

template<typename T>
constexpr TypeId unsigned_id() noexcept {
    if constexpr (std::is_integral_v<T> &&
                  !std::is_same_v<T, bool>) {
        return id_of<std::make_unsigned_t<T>>;
    }
    return {};
}

inline constexpr TypeId kUnsignedTypes[] = {
#define BUILTIN_TYPE(Name, id, T, rank) unsigned_id<T>(),
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

class TypeView {
public:
    constexpr explicit TypeView(TypeId id) noexcept
    : id_(id) {}

    constexpr bool valid() const noexcept {return ast::is_builtin_type(id_);}
    constexpr TypeId id() const noexcept {return id_;}
    constexpr std::string_view name() const noexcept {
        return ast::type_spelling(id_);
    }

    constexpr unsigned rank() const noexcept {
        return builtin_type_rank(id_);
    }
    constexpr std::size_t size() const noexcept {
        return valid() ? type_info(id_)->size : 0;
    }

    constexpr std::size_t alignment() const noexcept {
        return valid() ? type_info(id_)->alignment : 0;
    }

    constexpr TypeId unsigned_type() const noexcept {
       return valid() ? kUnsignedTypes[id_.index] : TypeId{};
    }

    constexpr bool is_integer() const noexcept {return rank() != 0;}
    constexpr bool is_signed() const noexcept {
        return valid() &&
            type_info(id_)->signedness == Signedness::Signed;
    }
private:
    TypeId id_;
};

template<typename T>
constexpr TypeView reflect() noexcept {
    return TypeView{id_of<T>};
}

constexpr TypeView reflect(TypeId id) noexcept {
    return TypeView{id};
}
}