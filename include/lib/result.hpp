/**
 * @file result.hpp
 * @brief Result 成功/错误值容器、模块错误枚举桥接和 TRY 传播宏。
 *
 * @par 数据所有权
 * Result 自己持有 std::variant<T, ErrorTag> 中恰好一个分支；成功值/错误值都
 * 随 Result 移动或复制。Result 不拥有 ErrorTag 可能引用的外部资源。
 *
 * @par 与其他模块的关系
 * 模块通常返回 CodeResult<T>（ErrorTag 为诊断别名 CodeError）；各模块用
 * DEFINE_ERROR_ENUM 定义自己的 error_code 类别，失败来源由 error_code 类别
 * 和 Debug 构建的 Diagnostic 位置共同表达。
 *
 * @par 设计约束
 * - 访问 value()/error() 前必须分别确认 is_ok()/!is_ok()；错误分支不会隐式
 *   转换为成功值。
 * - TRY/TRY_PTR 只在 GNU/Clang 扩展下定义；TRY_INTO/TRY_VOID 不依赖语句表达式。
 * - 错误传播只移动已有的 ErrorTag，不重新构造错误；每次显式 make_error_code
 *   才产生新的来源位置。
 */

#pragma once

#include "lib/diagnostic.hpp"

#include <concepts>
#include <functional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

/**
 * @brief 包含成功值或错误标记的轻量 Result。
 * @tparam ErrorTag 错误类型；CodeResult 使用 CodeError。
 * @tparam T 成功值类型。
 * @invariant data_ 的 variant 索引只能是 0（成功）或 1（错误）。
 * @note value()/error() 是无检查访问器；错误状态下调用 value() 或成功状态下
 *       调用 error() 违反前置条件，底层 std::variant 会走异常/终止路径。
 */
template <typename ErrorTag, typename T>
class [[nodiscard]] Result {
public:
    // 构造正确分支，并判断是否可以不抛出异常
    static constexpr Result Ok(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Result(std::in_place_index<0>, std::move(value));
    }

    //构造错误分支
    static constexpr Result Err(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>) {
        return Result(std::move(error));
    }

    // 允许 return error 在不同的成功类型之间传递同一种错误。
    constexpr Result(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>)
        : data_(std::in_place_index<1>, std::move(error)) {}

    // return make_error_code(...) 只能隐式转换一次。直接在调用处记录位置。
    Result(std::error_code code,
           std::source_location loc = std::source_location::current()) noexcept
        requires std::same_as<ErrorTag, Diagnostic>
        : Result(Diagnostic(code, loc)) {}

    /// 把空指针转为错误，否则包装为成功值。
    static constexpr Result from_ptr(T ptr, ErrorTag err_on_null)
        noexcept(std::is_nothrow_move_constructible_v<ErrorTag>)
        requires std::is_pointer_v<T>
    {
        return ptr ? Ok(ptr) : Err(std::move(err_on_null));
    }

    /// 调用返回指针的函数：非空包装为成功，空指针包装为 err_on_null。
    template <typename Fn, typename... Args>
        requires std::invocable<Fn, Args...> &&
                 std::is_pointer_v<std::invoke_result_t<Fn, Args...>>
    static constexpr auto try_call(ErrorTag err_on_null, Fn&& fn, Args&&... args) {
        using Ret = std::invoke_result_t<Fn, Args...>;
        Ret ptr = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
        return Result<ErrorTag, Ret>::from_ptr(ptr, std::move(err_on_null));
    }

    /// true 表示持有成功值。
    constexpr bool is_ok() const noexcept { return data_.index() == 0; }
    /// 显式 bool 转换，等价于 is_ok()。
    constexpr explicit operator bool() const noexcept { return is_ok(); }

    /// 访问成功值；要求 is_ok()。&& 重载把值移出。
    constexpr T& value() & noexcept { return std::get<0>(data_); }
    constexpr const T& value() const& noexcept { return std::get<0>(data_); }
    constexpr T&& value() && noexcept { return std::get<0>(std::move(data_)); }

    /// 访问错误值；要求 !is_ok()。&& 重载把错误移出。
    constexpr const ErrorTag& error() const& noexcept { return std::get<1>(data_); }
    constexpr ErrorTag&& error() && noexcept { return std::get<1>(std::move(data_)); }

private:
    //  显式按索引 0 原地构造正常值，避免 T 与 ErrorTag 类型相同/可转换时的重载歧义
    constexpr Result(std::in_place_index_t<0>, T&& value)
        noexcept(std::is_nothrow_move_constructible_v<T>)
        : data_(std::in_place_index<0>, std::move(value)) {}

    std::variant<T, ErrorTag> data_; ///< 0=成功值，1=错误值。
};

/**
 * @brief 只有成功/失败状态、无成功值的 Result 特化。
 * @invariant data_ 为 monostate（成功）或 ErrorTag（失败）。
 */
template <typename ErrorTag>
class [[nodiscard]] Result<ErrorTag, void> {
public:
    /// 构造成功状态。
    static constexpr Result Ok() noexcept {
        return Result(std::in_place_index<0>);
    }

    /// 从 std::error_code 构造 Debug 诊断；实现同主模板。
    Result(std::error_code code,
           std::source_location loc = std::source_location::current()) noexcept
        requires std::same_as<ErrorTag, Diagnostic>
        : Result(Diagnostic(code, loc)) {}

    /// 构造错误状态。
    static constexpr Result Err(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>) {
        return Result(std::move(error));
    }

    constexpr Result(ErrorTag error) noexcept (std::is_nothrow_move_constructible_v<ErrorTag>)
    : data_(std::in_place_index<1>, std::move(error)) {}

    /// true 表示成功。
    constexpr bool is_ok() const noexcept { return data_.index() == 0; }
    /// 显式 bool 转换，等价于 is_ok()。
    constexpr explicit operator bool() const noexcept { return is_ok(); }
    /// 成功状态没有值可读；仅用于满足调用方 is_ok() 后的统一访问形式。
    constexpr void value() const noexcept {(void)std::get<0>(data_); }
    /// 访问错误值；要求 !is_ok()。
    const constexpr ErrorTag& error() const& noexcept {return std::get<1>(data_); }
    constexpr ErrorTag&& error() && noexcept {return std::get<1>(std::move(data_)); }
private:
    constexpr Result(std::in_place_index_t<0>) noexcept
        : data_(std::in_place_index<0>) {}
    std::variant<std::monostate, ErrorTag> data_; ///< 0=成功，1=错误。
};

/**
 * @brief 声明模块错误枚举的 error_category 和 make_error_code 重载。
 * @param EnumType 枚举类型；switch 分支应覆盖其所有错误值。
 * @param DomainName 错误类别名（写入 std::error_category::name()）。
 * @param MessageSwitchBody 对 EnumType 各枚举值的 `case` 分支集合。
 * @pre 应在与 EnumType 相同的命名空间作用域展开，且只能展开一次。
 * @note 枚举值的数值直接成为 error_code.value()；调用方需自行避免与成功/其他
 *       约定冲突。宏定义中的反斜杠续行不得修改。
 */
#define DEFINE_ERROR_ENUM(EnumType, DomainName, MessageSwitchBody)                 \
    namespace detail {                                                             \
    struct EnumType##Category final : std::error_category {                        \
        const char* name() const noexcept override { return DomainName; }          \
        std::string message(int ev) const override {                               \
            switch (static_cast<EnumType>(ev)) { MessageSwitchBody }               \
            return "unknown error";                                                \
        }                                                                          \
    };                                                                             \
    inline const EnumType##Category k##EnumType##Category{};                       \
    }                                                                              \
    inline std::error_code make_error_code(EnumType e) noexcept {                  \
        return {static_cast<int>(e), detail::k##EnumType##Category};               \
    }                                                                              \
    template <>                                                                    \
    struct std::is_error_code_enum<EnumType> : std::true_type {}
/// 各模块共用返回类型；错误含义由 error_code 类别与 Debug 来源位置区分。
template <typename T>
using CodeResult = Result<CodeError, T>;

#define RESULT_JOIN_IMPL(a, b) a##b
#define RESULT_JOIN(a, b) RESULT_JOIN_IMPL(a, b)
/**
 * @brief 失败时从当前函数提前返回错误、成功时产生值的传播宏。
 * @pre 仅 GNU/Clang 提供；当前函数返回的 Result 必须使用同一 ErrorTag。
 * @post 成功时值为右值；失败时错误被移动返回，不重新记录来源位置。
 * @warning 仅可在有返回值的函数中使用；表达式只求值一次。
 */
#if defined(__GNUC__) || defined(__clang__)
#define TRY(...)                                                          \
    __extension__ ({                                                      \
        auto&& ttc_try_result = (__VA_ARGS__);                            \
        if (!ttc_try_result.is_ok()) {                                    \
            return std::move(ttc_try_result).error();                     \
        }                                                                 \
        std::move(ttc_try_result).value();                                \
    })

/// 空指针时返回调用方给出的 err_tag，否则产生非空指针值。
#define TRY_PTR(ptr_expr, err_tag)                                        \
    __extension__ ({                                                      \
        auto ttc_try_ptr = (ptr_expr);                                    \
        if (ttc_try_ptr == nullptr) {                                     \
            return (err_tag);                                             \
        }                                                                 \
        ttc_try_ptr;                                                      \
    })
#endif

/**
 * @brief 失败时提前返回错误，成功时赋值给 lhs 的传播宏。
 * @note 使用 __LINE__ 拼接临时变量名，因此同一物理行最多展开一次。
 */
#define TRY_INTO(lhs, ...)                                                \
    auto RESULT_JOIN(ttc_try_, __LINE__) = (__VA_ARGS__);                              \
    if (!RESULT_JOIN(ttc_try_, __LINE__).is_ok()) {                                    \
        return std::move(RESULT_JOIN(ttc_try_, __LINE__)).error();                     \
    }                                                                     \
    lhs = std::move(RESULT_JOIN(ttc_try_, __LINE__)).value()

/**
 * @brief 失败时从当前函数提前返回错误、成功时丢弃结果的传播宏。
 * @note 适用于 Result<ErrorTag, void>，也适用于调用方不关心成功值的
 *       CodeResult<T>；成功值不会被移动或返回。
 * @post 失败时从当前函数返回错误；成功时继续执行且不产生值。
 */
#define TRY_VOID(...)                                                     \
    do {                                                                  \
        auto ttc_try_v_ = (__VA_ARGS__);                                  \
        if (!ttc_try_v_.is_ok()) {                                        \
            return std::move(ttc_try_v_).error();                         \
        }                                                                 \
    } while (false)
