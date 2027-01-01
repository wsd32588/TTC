/**
 * @file relation.hpp
 * @brief 以访问器表示对象关系的轻量 Relation/Multiplicity 工具。
 *
 * @par 数据所有权
 * Relation 只按值保存调用方提供的 Accessor；它不拥有 From/To 指向的数据。
 * 访问器中的引用、指针或索引应保证在 Relation 使用期间仍然有效。
 *
 * @par 与其他模块的关系
 * 当前只提供“每个来源最多一个目标”的关系组合（compose）；
 * 目标对象、符号表和 AST/IR 表仍由各自模块拥有，Relation 只描述如何查询。
 *
 * @par 设计约束
 * Multiplicity 用来表达关系基数；本工具不自动校验 ExactlyOne/OneOrMore，
 * 调用方必须保证 accessor 实际满足声明的基数。
 */

#pragma once

#include <cstdint>
#include <utility>
#include <concepts>

namespace relation {

enum class Multiplicity : std::uint8_t {
    ZeroOrOne,   ///< 0..1：目标可以不存在。
    ExactlyOne,  ///< 1..1：目标必须存在。
    ZeroOrMore,  ///< 0..N：零个或多个目标。
    OneOrMore,   ///< 1..N：一个或多个目标。
};

/// 判断基数是否允许空集合。
constexpr bool allows_empty(Multiplicity m) noexcept {
    return m == Multiplicity::ZeroOrOne || m == Multiplicity::ZeroOrMore;
}

/// 判断基数是否允许多个目标。
constexpr bool allows_many(Multiplicity m) noexcept {
    return m == Multiplicity::ZeroOrMore || m == Multiplicity::OneOrMore;
}

/**
 * @brief 从来源对象查询目标对象的只读关系视图。
 * @tparam From 来源编号/键类型。
 * @tparam To 目标编号/键类型；无效值使用 To{}。
 * @tparam M 声明的基数；当前只作为类型级契约和 compose 的约束。
 * @tparam Accessor 可调用对象，签名等价于 To(From)。
 * @invariant Relation 不缓存查询结果，也不验证 Accessor 是否满足 M。
 */
template <typename From, typename To, Multiplicity M, typename Accessor>
class Relation {
public:
    constexpr explicit Relation(Accessor accessor) :
    accessor_(std::move(accessor)){}

    /**
     * @brief 查询 id 对应的目标。
     * @return Accessor 的结果；关系不存在时由 Accessor 返回无效 To。
     * @note 本函数不产生副作用；复杂度取决于 Accessor。
     */
    [[nodiscard]] constexpr To get(From id) const {
        return accessor_(id);
    }

    using from_type = From;
    using to_type = To;

    static constexpr Multiplicity multiplicity = M;


private:
    Accessor accessor_; ///< 按值保存的查询回调；其引用的外部数据由调用方保证有效。
};

/**
 * @brief 组合两条 0..1 关系：先查 lhs，再用中间目标查 rhs。
 * @tparam Left 第一条关系，multiplicity 必须为 0..1。
 * @tparam Right 第二条关系，multiplicity 必须为 0..1，且 from_type 等于 Left::to_type。
 * @return 新的 Relation<From, To, ZeroOrOne>，按值保存两个 Accessor 的拷贝。
 * @pre 两条关系都声明为 ZeroOrOne；若 lhs.get(id) 返回无效 To{}，不调用 rhs。
 * @note 组合结果的基数是 0..1，但本函数不验证两个源关系是否实际唯一；
 *       ZeroOrMore/OneOrMore（多目标）关系不能通过当前约束组合。
 * @par Complexity
 * 一次组合只构造 lambda 并复制 Accessor；每次 get 的调用次数和代价由两个
 * Accessor 决定。
 */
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
