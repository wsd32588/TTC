#pragma once

#include "lib/diagnostic.hpp"

#include <concepts>
#include <functional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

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

    static constexpr Result from_ptr(T ptr, ErrorTag err_on_null)
        noexcept(std::is_nothrow_move_constructible_v<ErrorTag>)
        requires std::is_pointer_v<T>
    {
        return ptr ? Ok(ptr) : Err(std::move(err_on_null));
    }

    template <typename Fn, typename... Args>
        requires std::invocable<Fn, Args...> &&
                 std::is_pointer_v<std::invoke_result_t<Fn, Args...>>
    static constexpr auto try_call(ErrorTag err_on_null, Fn&& fn, Args&&... args) {
        using Ret = std::invoke_result_t<Fn, Args...>;
        Ret ptr = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
        return Result<ErrorTag, Ret>::from_ptr(ptr, std::move(err_on_null));
    }

    constexpr bool is_ok() const noexcept { return data_.index() == 0; }
    constexpr explicit operator bool() const noexcept { return is_ok(); }

    constexpr T& value() & noexcept { return std::get<0>(data_); }
    constexpr const T& value() const& noexcept { return std::get<0>(data_); }
    constexpr T&& value() && noexcept { return std::get<0>(std::move(data_)); }

    constexpr const ErrorTag& error() const& noexcept { return std::get<1>(data_); }
    constexpr ErrorTag&& error() && noexcept { return std::get<1>(std::move(data_)); }

private:
    //  显式按索引 0 原地构造正常值，避免 T 与 ErrorTag 类型相同/可转换时的重载歧义
    constexpr Result(std::in_place_index_t<0>, T&& value)
        noexcept(std::is_nothrow_move_constructible_v<T>)
        : data_(std::in_place_index<0>, std::move(value)) {}

    std::variant<T, ErrorTag> data_;
};

template <typename ErrorTag>
class [[nodiscard]] Result<ErrorTag, void> {
public:
    static constexpr Result Ok() noexcept {
        return Result(std::in_place_index<0>);
    }

    Result(std::error_code code,
           std::source_location loc = std::source_location::current()) noexcept
        requires std::same_as<ErrorTag, Diagnostic>
        : Result(Diagnostic(code, loc)) {}

    static constexpr Result Err(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>) {
        return Result(std::move(error));
    }

    constexpr Result(ErrorTag error) noexcept (std::is_nothrow_move_constructible_v<ErrorTag>)
    : data_(std::in_place_index<1>, std::move(error)) {}

    constexpr bool is_ok() const noexcept { return data_.index() == 0; }
    constexpr explicit operator bool() const noexcept { return is_ok(); }
    constexpr void value() const noexcept {(void)std::get<0>(data_); }
    const constexpr ErrorTag& error() const& noexcept {return std::get<1>(data_); }
    constexpr ErrorTag&& error() && noexcept {return std::get<1>(std::move(data_)); }
private:
    constexpr Result(std::in_place_index_t<0>) noexcept
        : data_(std::in_place_index<0>) {}
    std::variant<std::monostate, ErrorTag> data_;
};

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
// 各模块共用返回类型，错误的来源和含义由 error_code 的类别决定。
template <typename T>
using CodeResult = Result<CodeError, T>;

#define RESULT_JOIN_IMPL(a, b) a##b
#define RESULT_JOIN(a, b) RESULT_JOIN_IMPL(a, b)
// GNU 语句表达式允许宏在失败时从调用者返回，成功时产生一个值。
#if defined(__GNUC__) || defined(__clang__)
#define TRY(...)                                                          \
    __extension__ ({                                                      \
        auto&& ttc_try_result = (__VA_ARGS__);                            \
        if (!ttc_try_result.is_ok()) {                                    \
            return std::move(ttc_try_result).error();                     \
        }                                                                 \
        std::move(ttc_try_result).value();                                \
    })

#define TRY_PTR(ptr_expr, err_tag)                                        \
    __extension__ ({                                                      \
        auto ttc_try_ptr = (ptr_expr);                                    \
        if (ttc_try_ptr == nullptr) {                                     \
            return (err_tag);                                             \
        }                                                                 \
        ttc_try_ptr;                                                      \
    })
#endif

#define TRY_INTO(lhs, ...)                                                \
    auto RESULT_JOIN(ttc_try_, __LINE__) = (__VA_ARGS__);                              \
    if (!RESULT_JOIN(ttc_try_, __LINE__).is_ok()) {                                    \
        return std::move(RESULT_JOIN(ttc_try_, __LINE__)).error();                     \
    }                                                                     \
    lhs = std::move(RESULT_JOIN(ttc_try_, __LINE__)).value()

#define TRY_VOID(...)                                                     \
    do {                                                                  \
        auto ttc_try_v_ = (__VA_ARGS__);                                  \
        if (!ttc_try_v_.is_ok()) {                                        \
            return std::move(ttc_try_v_).error();                         \
        }                                                                 \
    } while (false)
