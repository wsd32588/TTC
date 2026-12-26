#pragma once

#include <cstdint>
#include <utility>
#include <concepts>

namespace relation {

enum class Multiplicity : std::uint8_t {
    ZeroOrOne,   // 0..1
    ExactlyOne,  // 1..1
    ZeroOrMore,  // 0..N
    OneOrMore,   // 1..N
};

constexpr bool allows_empty(Multiplicity m) noexcept {
    return m == Multiplicity::ZeroOrOne || m == Multiplicity::ZeroOrMore;
}

constexpr bool allows_many(Multiplicity m) noexcept {
    return m == Multiplicity::ZeroOrMore || m == Multiplicity::OneOrMore;
}

// From 来源类型, To 目标类型, M 关系基数, Accessor 实际访问方法
template <typename From, typename To, Multiplicity M, typename Accessor>
class Relation {
public:
    constexpr explicit Relation(Accessor accessor) :
    accessor_(std::move(accessor)){}

    [[nodiscard]] constexpr To get(From id) const {
        return accessor_(id);
    }

    using from_type = From;
    using to_type = To;

    static constexpr Multiplicity multiplicity = M;


private:
    Accessor accessor_;
};

template<typename Left, typename Right>
requires std::same_as<
    typename Left::to_type,
    typename Right::from_type
> && (Left::multiplicity == Multiplicity::ZeroOrOne)
  && (Right::multiplicity == Multiplicity::ZeroOrOne)
constexpr auto compose(Left lhs, Right rhs) {
    using From = typename Left::from_type;
    using To = typename Right::to_type;

    auto lookup = [lhs, rhs](From id) -> To {
        const auto mid = lhs.get(id);

        if (!mid.valid()) {
            return To{};
        }

        return rhs.get(mid);
    };

    return Relation<
    From, To, Multiplicity::ZeroOrOne, decltype(lookup)>(std::move(lookup));
}
}